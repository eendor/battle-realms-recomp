# Snippet: xrefs to input-related imports and decompilation of the app/window init path.
SLOTS = {
    "GetAsyncKeyState": 0x77e2e0, "SetCursorPos": 0x77e2ec, "ClientToScreen": 0x77e2f0,
    "ScreenToClient": 0x77e2f4, "GetCursorPos": 0x77e324, "ClipCursor": 0x77e330,
    "GetWindowRect": 0x77e334, "DispatchMessageA": 0x77e338, "TranslateMessage": 0x77e33c,
    "GetMessageA": 0x77e340, "DefWindowProcA": 0x77e34c, "SetWindowLongA": 0x77e350,
    "GetWindowLongA": 0x77e310,
    "CreateWindowExA": 0x77e360, "RegisterClassA": 0x77e370, "LoadCursorA": 0x77e374,
    "RegisterWindowMessageA": 0x77e39c, "GetKeyState": 0x77e3a4, "ShowCursor": 0x77e3ac,
    "PeekMessageA": 0x77e3b4, "GetClientRect": 0x77e3b8, "EnumDisplaySettingsA": 0x77e3bc,
    "SetWindowPos": 0x77e3c0, "GetKeyboardLayout": 0x77e320, "SendMessageA": 0x77e394,
    "FindWindowA": 0x77e398, "GetSystemMetrics": 0x77e36c, "AdjustWindowRect": 0x77e364,
    "GetMonitorInfoA": 0x77e368, "MonitorFromWindow": 0x77e348, "EnumDisplayMonitors": 0x77e37c,
    "SystemParametersInfoA": 0x77e384, "GetForegroundWindow": 0x77e344, "GetActiveWindow": 0x77e2e4,
    "DirectInput8Create": 0x77e01c,
    "ImmGetCompositionStringA": 0x77e03c, "ImmReleaseContext": 0x77e040,
    "ImmSetCandidateWindow": 0x77e044, "ImmNotifyIME": 0x77e048, "ImmGetOpenStatus": 0x77e04c,
    "ImmSetCompositionWindow": 0x77e050, "ImmGetContext": 0x77e054, "ImmSetOpenStatus": 0x77e058,
    "Direct3DCreate9Ex": 0x77e428, "Direct3DCreate9": 0x77e42c, "CreateDXGIFactory1": 0x77e43c,
    "timeSetEvent": 0x77e3cc, "timeGetTime": 0x77e3dc,
    "OpenClipboard": 0x77e30c, "GetClipboardData": 0x77e300,
}
for nm, slot in SLOTS.items():
    refs = []
    for r in idautils.XrefsTo(slot):
        refs.append(f"{r.frm:#x}({fname(r.frm)})")
    print(f"{nm:28s} {slot:#x}: {len(refs)} refs")
    for x in refs:
        print("     ", x)
