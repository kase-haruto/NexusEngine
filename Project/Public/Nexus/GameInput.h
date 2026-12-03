#pragma once
#include "GameServices.h"
#define NEXUS_INPUT_COMMAND "nexus.engine.input"
#define NEXUS_INPUT_PROTOCOL_VERSION 1u
#define NEXUS_GAMEPAD_COUNT 4u
/* XInputの公開配置に合わせた共通button bit。OS固有objectは公開しない。 */
typedef enum NexusGamepadButton {
    NEXUS_PAD_DPAD_UP=0x0001, NEXUS_PAD_DPAD_DOWN=0x0002,
    NEXUS_PAD_DPAD_LEFT=0x0004, NEXUS_PAD_DPAD_RIGHT=0x0008,
    NEXUS_PAD_START=0x0010, NEXUS_PAD_BACK=0x0020,
    NEXUS_PAD_LEFT_STICK=0x0040, NEXUS_PAD_RIGHT_STICK=0x0080,
    NEXUS_PAD_LEFT_SHOULDER=0x0100, NEXUS_PAD_RIGHT_SHOULDER=0x0200,
    NEXUS_PAD_A=0x1000, NEXUS_PAD_B=0x2000, NEXUS_PAD_X=0x4000, NEXUS_PAD_Y=0x8000
} NexusGamepadButton;
#pragma pack(push, 8)
/*-----------------------------------------------------------------------------------------
 * NexusInputFrameV1
 * - 所有Windowから同じframeに採取された値コピー。空target/空requestへの応答
 * - key番号はWindows Virtual-Key。Native pointerやOS Windowを公開しない
 * - pressed/releasedはframe内で消費しないため、複数の言語・Systemから同じedgeを読める
 *---------------------------------------------------------------------------------------*/
typedef struct NexusInputFrameV1 {
    uint8_t down[256], pressed[256], released[256];
    float mouseX, mouseY, deltaX, deltaY, wheel;
    uint32_t focused, reserved[2];
} NexusInputFrameV1;
/*-----------------------------------------------------------------------------------------
 * NexusGamepadRequestV1 / NexusGamepadsFrameV1
 * - 同じInput V1 commandのoperation=1要求。空requestの800 byte応答は変更しない
 * - 4台分を一括コピーし、毎buttonのInteropやManaged側のNative device所有を防ぐ
 *---------------------------------------------------------------------------------------*/
typedef struct NexusGamepadRequestV1 { uint32_t operation; } NexusGamepadRequestV1;
typedef struct NexusGamepadStateV1 {
    uint32_t connected,connectedThisFrame,disconnectedThisFrame;
    uint32_t down,pressed,released;
    float leftStick[2],rightStick[2],leftTrigger,rightTrigger;
    uint32_t reserved[4];
} NexusGamepadStateV1;
typedef struct NexusGamepadsFrameV1 {
    uint32_t count,focused,reserved[2];
    NexusGamepadStateV1 pads[NEXUS_GAMEPAD_COUNT];
} NexusGamepadsFrameV1;
#define NEXUS_INPUT_MAX_ACTIONS 32u
/* operation=2は値snapshot、operation=4はTrigger eventを含むsnapshot。 */
typedef struct NexusInputActionRequestV1 {
    uint32_t operation;
    char context[64];
} NexusInputActionRequestV1;
typedef struct NexusInputActionStateV1 {
    char name[64];
    uint32_t kind;
    float value[2];
    uint32_t down, pressed, released;
} NexusInputActionStateV1;
typedef struct NexusInputActionsFrameV1 {
    uint32_t count, focused;
    char context[64];
    NexusInputActionStateV1 actions[NEXUS_INPUT_MAX_ACTIONS];
} NexusInputActionsFrameV1;
/* operation=4: 既存frameをprefixにした拡張snapshot。旧operation=2のlayoutは変更しない。 */
typedef enum NexusInputTriggerEvent {
    NEXUS_INPUT_STARTED=1, NEXUS_INPUT_ONGOING=2, NEXUS_INPUT_TRIGGERED=4,
    NEXUS_INPUT_COMPLETED=8, NEXUS_INPUT_CANCELED=16
} NexusInputTriggerEvent;
typedef struct NexusEnhancedInputFrameV1 {
    NexusInputActionsFrameV1 frame;
    uint32_t events[NEXUS_INPUT_MAX_ACTIONS];
} NexusEnhancedInputFrameV1;
/* operation=8: XYとイベントに各ActionのZと実際の値型を追加する。 */
typedef struct NexusEnhancedInputFrameV2 {
    NexusEnhancedInputFrameV1 base;
    float z[NEXUS_INPUT_MAX_ACTIONS];
    uint32_t kinds[NEXUS_INPUT_MAX_ACTIONS];
    uint8_t actionAssets[NEXUS_INPUT_MAX_ACTIONS][16]; /* UUIDの各byteを文字列表記と同じ順で保持。 */
} NexusEnhancedInputFrameV2;
/* operation=5: Add、6: Remove、7: Clear。変更は次frameへまとめて適用する。 */
typedef struct NexusInputContextRequestV1 {
    uint32_t operation;
    char context[64];
    int32_t priority;
} NexusInputContextRequestV1;
#pragma pack(pop)
#if defined(__cplusplus)
static_assert(sizeof(NexusInputFrameV1)==800);
static_assert(sizeof(NexusGamepadRequestV1)==4);
static_assert(sizeof(NexusGamepadStateV1)==64);
static_assert(sizeof(NexusGamepadsFrameV1)==272);
#endif

#if defined(__cplusplus)
static_assert(sizeof(NexusInputActionStateV1) == 88);
static_assert(sizeof(NexusInputActionsFrameV1) == 2888);
static_assert(sizeof(NexusEnhancedInputFrameV1) == 3016);
static_assert(sizeof(NexusEnhancedInputFrameV2) == 3784);
static_assert(sizeof(NexusInputContextRequestV1) == 72);
#endif
