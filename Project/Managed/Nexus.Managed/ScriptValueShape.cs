using System.Collections;
using System.Numerics;
using System.Reflection;
using System.Text;
using System.Text.Json.Nodes;

namespace Nexus.Managed;

/// <summary>追加型だけの値契約。型参照は世代のMetadataが所有し、Editorには値の記述だけを渡す。</summary>
internal sealed class ScriptValueShape
{
    private readonly Type type;
    private readonly ScriptValueShape? element;
    private readonly List<ScriptPropertyMetadata> fields = [];
    internal readonly string Kind;
    private const int MaxElements = 256;

    internal static bool IsExtended(Type t) => t.IsEnum || t == typeof(double) || t.IsArray ||
        (t.IsGenericType && t.GetGenericTypeDefinition() == typeof(List<>)) ||
        (t != typeof(string) && !t.IsPrimitive && t != typeof(Vector2) && t != typeof(Vector3) && t != typeof(Vector4) &&
         t.Assembly != typeof(object).Assembly && t.IsDefined(typeof(SerializableAttribute), false));

    internal ScriptValueShape(Type t, int depth)
    {
        type = t;
        if (depth > 4) throw new InvalidOperationException("Recursive or excessively deep serialized type.");
        if (t.IsEnum)
        {
            if (Enum.GetUnderlyingType(t) != typeof(int) || Enum.GetNames(t).Length is 0 or > 256)
                throw new InvalidOperationException("Expected an Int32 enum with 1..256 names.");
            Kind = "Enum";
        }
        else if (t.IsArray || (t.IsGenericType && t.GetGenericTypeDefinition() == typeof(List<>)))
        {
            var item = t.IsArray ? t.GetElementType()! : t.GetGenericArguments()[0];
            if (t.IsArray && t != item.MakeArrayType()) throw new InvalidOperationException("Only one-dimensional arrays are supported.");
            if (!item.IsEnum && item != typeof(bool) && item != typeof(int) && item != typeof(float) &&
                item != typeof(double) && item != typeof(string) && item != typeof(Vector2) &&
                item != typeof(Vector3) && item != typeof(Vector4))
                throw new InvalidOperationException($"Unsupported collection element: {item}");
            element = new ScriptValueShape(item, 0);
            Kind = (t.IsArray ? "Array:" : "List:") + element.Kind;
        }
        else if (t == typeof(bool)) Kind = "Bool";
        else if (t == typeof(int)) Kind = "Int";
        else if (t == typeof(float)) Kind = "Float";
        else if (t == typeof(double)) Kind = "Double";
        else if (t == typeof(string)) Kind = "String";
        else if (t == typeof(Vector2) || t == typeof(Vector3) || t == typeof(Vector4)) Kind = t.Name;
        else
        {
            if (t.IsAbstract || t.IsGenericType || typeof(Delegate).IsAssignableFrom(t) ||
                (!t.IsValueType && (t.BaseType != typeof(object) || t.GetConstructor(Type.EmptyTypes) == null)))
                throw new InvalidOperationException($"Expected a simple serializable data type: {t}");
            Kind = ScriptMetadata.Id("Record:" + t.FullName);
            var names = new HashSet<string>(StringComparer.Ordinal);
            foreach (var member in t.GetFields(BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic)
                                    .OrderBy(f => f.MetadataToken))
            {
                if (member.IsDefined(typeof(NonSerializedAttribute), false) ||
                    (!member.IsPublic && !member.IsDefined(typeof(SerializeField), false))) continue;
                var field = new ScriptPropertyMetadata(member, depth + 1);
                foreach (var name in new[] { field.Id }.Concat(field.Aliases))
                    if (!names.Add(name)) throw new InvalidOperationException($"Duplicate nested field: {name}");
                fields.Add(field);
            }
            if (fields.Count is 0 or > 64) throw new InvalidOperationException("Expected 1..64 serialized fields.");
        }
    }

    internal JsonObject Describe()
    {
        var shape = new JsonObject { ["kind"] = Kind };
        if (type.IsEnum)
        {
            var choices = new JsonArray();
            foreach (var name in Enum.GetNames(type))
                choices.Add(new JsonArray((int)Enum.Parse(type, name), ScriptMetadata.Id(name)));
            shape["choices"] = choices;
        }
        if (element != null) shape["element"] = element.Describe();
        if (fields.Count > 0)
        {
            var children = new JsonArray();
            foreach (var field in fields)
            {
                var child = field.Shape?.Describe() ?? new JsonObject { ["kind"] = field.Kind };
                child["id"] = field.Id;
                child["label"] = field.Label;
                child["aliases"] = new JsonArray(field.Aliases.Select(a => (JsonNode?)JsonValue.Create(a)).ToArray());
                children.Add(child);
            }
            shape["fields"] = children;
        }
        return shape;
    }

    internal JsonNode Encode(object? value)
    {
        if (value == null) throw new InvalidOperationException("Null serialized values are not supported.");
        if (element != null)
        {
            var items = (IList)value;
            CheckCount(items.Count);
            var array = new JsonArray();
            foreach (var item in items) array.Add(element.Encode(item));
            return array;
        }
        if (fields.Count > 0)
        {
            var record = new JsonObject();
            foreach (var field in fields) record[field.Id] = field.Read(value);
            return record;
        }
        if (type.IsEnum) return JsonValue.Create((int)value)!;
        JsonNode node = value switch
        {
            bool b => JsonValue.Create(b)!, int i => JsonValue.Create(i)!, float f => JsonValue.Create(f)!,
            double d => JsonValue.Create(d)!, string s => JsonValue.Create(s)!,
            Vector2 v => new JsonArray(v.X, v.Y), Vector3 v => new JsonArray(v.X, v.Y, v.Z),
            Vector4 v => new JsonArray(v.X, v.Y, v.Z, v.W),
            _ => throw new InvalidOperationException("Invalid serialized value.")
        };
        _ = Decode(node);
        return node;
    }

    private static void CheckCount(int count)
    {
        if (count > MaxElements) throw new InvalidOperationException("Collection exceeds 256 elements.");
    }

    internal object Decode(JsonNode? node)
    {
        if (node == null) throw new InvalidOperationException("Null serialized value.");
        if (element != null)
        {
            var array = node.AsArray();
            CheckCount(array.Count);
            // 全要素の検証が完了するまではゲーム側の既存コレクションを変更しない。
            var result = type.IsArray ? Array.CreateInstance(element.type, array.Count) : (IList)Activator.CreateInstance(type)!;
            for (int i = 0; i < array.Count; ++i)
            {
                var item = element.Decode(array[i]);
                if (type.IsArray) result[i] = item;
                else result.Add(item);
            }
            return result;
        }
        if (fields.Count > 0)
        {
            var record = node.AsObject();
            var instance = Activator.CreateInstance(type)!;
            foreach (var field in fields)
            {
                foreach (var key in new[] { field.Id }.Concat(field.Aliases))
                {
                    if (!record.TryGetPropertyValue(key, out var saved)) continue;
                    field.Restore(instance, saved ?? throw new InvalidOperationException("Null nested field."));
                    break;
                }
            }
            return instance;
        }
        if (type.IsEnum) return Enum.ToObject(type, node.GetValue<int>());
        if (type == typeof(bool)) return node.GetValue<bool>();
        if (type == typeof(int)) return node.GetValue<int>();
        if (type == typeof(double))
        {
            double d = node.GetValue<double>();
            if (!double.IsNaN(d) && !double.IsInfinity(d)) return d;
        }
        if (type == typeof(string))
        {
            var s = node.GetValue<string>();
            if (Encoding.UTF8.GetByteCount(s) <= 16384 && !s.Contains('\0')) return s;
        }
        float Number(JsonNode? n)
        {
            var f = n?.GetValue<float>() ?? throw new InvalidOperationException("Null component.");
            return GameMath.IsFinite(f) ? f : throw new InvalidOperationException("Nonfinite number.");
        }
        if (type == typeof(float)) return Number(node);
        if (node is JsonArray a)
        {
            if (type == typeof(Vector2) && a.Count == 2) return new Vector2(Number(a[0]), Number(a[1]));
            if (type == typeof(Vector3) && a.Count == 3) return new Vector3(Number(a[0]), Number(a[1]), Number(a[2]));
            if (type == typeof(Vector4) && a.Count == 4) return new Vector4(Number(a[0]), Number(a[1]), Number(a[2]), Number(a[3]));
        }
        throw new InvalidOperationException($"Invalid {Kind} value.");
    }
}
