# Experimental host-driven PSP message dialogs (NM077)

Five sceUtility message-dialog NIDs are now bound: InitStart (2AD8E239), Update (95FC253B), GetStatus (9A1C91D7), ShutdownStart (67AF3428), and Abort (4928BD96). This is an experimental subset, not a PSP-hardware-verified implementation. Their parameter versions (572, 580, 708 bytes), message/error modes, option bits and result offsets were researched from the supplied [PPSSPP](https://github.com/hrydgard/PPSSPP) `Core/Dialog/PSPMsgDialog.h/.cpp` and `Core/HLE/sceUtility.cpp` reference. Implementation is independent; no reference source is merged. The original lifecycle and memory checks for OSK and Savedata remain intact.

## C++ host integration

Set `NativeSessionConfig::message_dialog_enabled = true` only if the embedding host actually presents and collects dialog responses. After constructing a normal `NativeSession`, use its `utility_dialogs` service on the same serialized host thread. The default headless/X11 launcher does not enable this option and therefore explicitly rejects the initialization call with 0x80000004; no auto-accept or fabricated response is supplied. Existing C host ABI v1 is unchanged; this is a C++ adapter seam, not a stable binary ABI.

Call `pending_message()` between bounded native execution batches. A request includes a bounded text snapshot (or raw error code), optional custom OK/cancel labels, and the allowed actions/default preference. Present the request to the user as plain text and choose an allowed `MessageButton::YesOrOk`, `No` or `Cancel` only after actual host input. `submit_message(button)` returns false for a wrong/duplicate/late action. The next valid guest Update commits the result; the host does not directly edit guest memory. A guest Abort cancels any pending host response and defers completion to Update. Shutdown follows the existing shared utility lifecycle. OSK, Savedata and Message cannot be active simultaneously.

Supported layout subset: V1 message/error with cancel, V2 text with optional Yes/No/default-No or error with cancel, V3 message/error with explicit Yes/No or OK and optional no-cancel, labels and default-No. Unknown/conflicting options, unsupported no-action configurations, invalid sizes/modes/error codes and changed guest descriptors are explicitly rejected. The descriptor snapshot is checked before every accepted host action and result writeback. Only the result word at +48 and, for V2/V3, the pressed-button word at +576 are written. V1 has no button word. A V2 non-Yes/No cancel writes 0 to the button field. An abort writes 0 to the result and button fields in this provisional subset.

## Remaining accuracy and frontend work

The current generic virtual-clock initialize/shutdown transitions are reused (1000us each); real PSP rendering, fade and update-count/timing, message sounds, language/font/layout, physical button mapping, common result semantics and exact invalid-parameter/abort timing still need PSP comparison. The host owns presentation; no window-dialog implementation or C host extension is provided yet. Text is a bounded byte string and is not interpreted as markup or executable input. Hardware/other commercial title validation remains open.

Validation: synthetic real translated PRX calls Update, V1/V2/V3 output bounds, one explicit response, no automatic result, custom labels, no-cancel, descriptor mutation, shared OSK exclusion, disabled service, abort and common NativeSession opt-in/instance isolation. See `tests/fixtures/message_host.cpp` and CTest `nativemaker_message_tests`.

For project-wide acknowledgments of [psprecomp](https://github.com/sp00nznet/psprecomp) and [PPSSPP](https://github.com/hrydgard/PPSSPP), including their distinct roles, see [Provenance and licensing](PROVENANCE.md).
