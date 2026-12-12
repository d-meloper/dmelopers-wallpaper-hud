# Settings UI source reference

The asset/preset library adapts the card/grid layout, grouped favorites, and apply/menu interaction from Block Pet's `src/pages/preference/components/presets/index.vue`. Both lists use `src/features/assets/presets/LibraryCatalogGrid.vue` and the same local styles and reorder adapter. DMeloper's Settings `src/patterns/CatalogGrid.vue` at commit `4e590acd832dd2b97396f43d7eb0fad008426fca` is the design reference. The HUD app supplies actions and native catalog persistence.

Shared UI updates are adapted from DMeloper's Settings v1.0.0 (MIT, Copyright (c) 2026 DMeloper): `useInputDraft`, `useSettingsTeleportScope`, `preference-tooltip`, `preference-option-group`, scoped preference/portal styling, slider tooltip scope, and name-dialog IME/focus handling. The source's i18n/host layers are adapted to this HUD's locale and native bridge; no additional runtime dependencies are introduced.

The common color picker uses DMeloper's Settings `src/components/color-picker` and `settingsUiHost.ts` at commit `4e590acd832dd2b97396f43d7eb0fad008426fca` (MIT, Copyright (c) 2025 ayangweb and 2026 DMeloper). HUD supplies localization, the screen-color host, and the adapters for object and preset edits.

This HUD settings frontend ports the actual reusable presentation code from DMeloper's Block Pet: `src/config/theme.ts`, `uno.config.ts`, `pro-list`, `pro-list-item`, `preference-sections`, `preference-option-group`, `preference-tooltip`, `preference-info`, `option-transition`, and `default-snap-slider` with its display/snap helpers. The theme/config and common component files retain the original UI algorithms, tokens, spacing, motion, tooltip and slider behavior. The slider receives its localized default suffix through a prop instead of the original product's i18n store. `useThemeVars` and `usePreferenceTheme` are adapted from the same source to bind the native HUD settings without Tauri or a second persistence owner. The source project includes components derived from ayangweb/BongoCat. The HUD library layout, bindings, native host, and product behavior belong to this project. No Tauri, pet renderer, or original product persistence code is included.

MIT License

Copyright (c) 2025 ayangweb
Copyright (c) 2026 DMeloper
Copyright (c) 2013-present Cole Bemis (Feather-derived Lucide icons)
Copyright (c) 2018-present Ant UED, https://xtech.antfin.com/ (Ant Design Icons)
Copyright (c) 2024 Hakim Saoudi (the `@solar-icons/vue` component package)

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## Solar icons

Solar by 480 Design is bundled locally through UnoCSS. The Solar collection uses `@iconify-json/solar` and the exact Circle Bold, Circle Linear, and Refresh Linear glyphs stored under `src/icons/`.
The settings sidebar uses the Inbox Linear and Widget Plus Linear paths from [`@solar-icons/react` 2.8.0](https://www.npmjs.com/package/@solar-icons/react/v/2.8.0), stored under `src/icons/`.
The ObjectEditor image details use Flat Brush Linear and Shadow Linear from the same package, stored under `src/icons/`.
The native canvas context menu also uses flattened Solar paths in `../src/native/hud_context_menu_icons.inl`, including Structure Linear and Structure Broken from `@iconify-json/solar` 1.2.5 and Menu Dots Linear, Close Linear, Circle Bottom Down Linear, Login 2 Linear, and Tuning 2 Linear from `@solar-icons/vue` 2.8.0. Inbox In Linear is from `@solar-icons/react` 2.8.0.
The canvas slot controls use rasterized Move Bold and Link Minimalistic 2 Bold from `@solar-icons/vue` 2.8.0 in `../src/native/domains/editor/editor_slot_action_icons.inl`. The ObjectEditor transform control uses the same Link Minimalistic 2 Bold paths from `src/icons/solar-link-minimalistic-2-bold.json`.
The canvas drag lock and rotation controls use rasterized Lock Unlocked Linear, Lock Bold, and Restart Bold from `@solar-icons/react` 2.8.0 in the same native icon file.

- Original icon set: https://www.figma.com/community/file/1166831539721848736
- Iconify data/source: https://github.com/iconify/icon-sets/tree/master/json/solar.json
- Circle Bold, Circle Linear, Refresh Linear, Flat Brush Linear, and Shadow Linear path source (Solar Icons 2.8.0): https://github.com/saoudi-h/solar-icons
- License: Creative Commons Attribution 4.0 International (CC BY 4.0), https://creativecommons.org/licenses/by/4.0/
- The icons use the application's semantic colors and may be resized to fit controls; the icon shapes are retained.

## Lucide icons

Lucide by the Lucide Contributors is available locally through `@iconify-json/lucide`.

- Source: https://github.com/lucide-icons/lucide
- License source: https://github.com/lucide-icons/lucide/blob/main/LICENSE
- License: ISC. Lucide includes derivative work from Feather icons.

Copyright (c) 2026 Lucide Icons and Contributors. Feather-derived icons retain Copyright (c) 2013-present Cole Bemis under the MIT terms reproduced above.

Permission to use, copy, modify, and/or distribute this software for any purpose with or without fee is hereby granted, provided that the above copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.

## Notion mark

The About page reuses the local Notion vector from DMeloper's Block Pet About page. Notion's name and mark belong to their respective owner.

Vue, Ant Design Vue, VueUse, es-toolkit, Vite, UnoCSS and their build dependencies retain their respective package licenses. App Information uses the GitHub Filled glyph from `@ant-design/icons-vue` as in Block Pet. These notices are also embedded in the single-file production HTML.
