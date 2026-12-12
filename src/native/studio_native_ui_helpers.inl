// Included after shared utility aliases, inside hud's anonymous namespace.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

int inputApplyCommand(int id) {
    switch (id) {
    case projectFpsId: return projectFpsApplyId;
    default: return 0;
    }
}

void metricJson(std::ostream& out, const MetricReading& reading) {
    out << "{\"current\":";
    if (reading.current) out << *reading.current; else out << "null";
    out << ",\"average\":";
    if (reading.average) out << *reading.average; else out << "null";
    out << ",\"validSamples\":" << reading.validSamples << '}';
}
bool labelFits(HWND window) {
    RECT client{};
    if (!GetClientRect(window, &client)) return false;
    const auto dc = GetDC(window);
    if (!dc) return false;
    const auto font = reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0));
    const auto original = font ? SelectObject(dc, font) : nullptr;
    auto measured = client;
    const auto value = text(window);
    DrawTextW(dc, value.c_str(), static_cast<int>(value.size()), &measured,
              DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    if (original) SelectObject(dc, original);
    ReleaseDC(window, dc);
    return measured.bottom - measured.top <= client.bottom - client.top;
}
