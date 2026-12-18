# Outliner folders

Save the scene level, stop Play, then click **+ Folder** above Outliner search.
Drag a root object onto a folder, or right-click the object and choose **Move
to folder**. Its existing children appear with it. Choose **No folder** to
remove the grouping. Right-click a folder to rename it or delete just the
folder; this never deletes its objects.

Folders are flat editor-only groups, not transform parents. They do not change
world transforms, colliders, or game data. Search lists matching objects
regardless of folder collapse. Folder edits save immediately to the sibling
`<level>.outliner.json` file and are separate from scene Undo. To share the
grouping, share that sidecar with the level. Save As creates a new level path
that does not automatically inherit the sidecar.
