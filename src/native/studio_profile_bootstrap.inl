// Included after runningExecutableDirectory(), inside hud's anonymous namespace.
#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO || \
    (defined(HUD_USER_BUILD) && HUD_USER_BUILD)
#error "This file requires the Wallpaper HUD Studio host."
#endif

std::filesystem::path authoringSourceRoot() {
    for (auto seed:{std::filesystem::current_path(),runningExecutableDirectory()}) {
        for (unsigned depth=0;depth<9;++depth) {
            const auto source=seed/L"content"/L"assets"/L"block-hud"/L"revisions"/L"r1.dev.40"/L"manifest.json";
            if (std::filesystem::is_regular_file(profile_detail::ioPath(source))) return seed;
            const auto parent=seed.parent_path(); if (parent==seed) break; seed=parent;
        }
    }
    return {};
}
