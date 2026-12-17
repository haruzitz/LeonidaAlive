# Third-Party Open-Source Notices (`THIRD-PARTY.md`)

**Leonida Alive** is licensed under the **MIT License**. Parts of its GTA VI `1.0.2.1` pedestrian archetype/gender tables, standing conversation gesture clip hashes, Win32 GDI+ layered HUD architecture, and living-world social concepts incorporate or adapt MIT-licensed work from the following open-source projects:

---

## 1. Leonida Voices (`v1.3.1`)
- **Author:** `ssyst3mfr`
- **License:** MIT License
- **Scope in Leonida Alive:** GTA VI `1.0.2.1` pedestrian model hash lookup table (`native-asi/src/peds_table.inc`), verified standing conversation gesture clip hashes (`native-asi/src/talkclips_table.inc`), seasonal weather hash names, Gemini 3.8 TTS request format, and Win32 GDI+ layered window overlay pattern (`WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST`).
- **Note:** Only MIT-licensed components of Leonida Voices were used; no GPL-3.0 or LGPL components were included.

```text
MIT License

Copyright (c) 2026 ssyst3mfr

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
```

---

## 2. ViceNET
- **Author:** `trevaun23` (`https://github.com/trevaun23/ViceNET`)
- **License:** MIT License
- **Scope in Leonida Alive:** Architectural inspiration for living-world social feed, dynamic city news, gossip propagation, persistent NPC relationships, and in-game phone app integration.

```text
MIT License

Copyright (c) 2026 trevaun23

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
```

---

## 3. VISE Host C ABI (`vise.h`) & `ui_kit.luau` / ViceHook SDK / Kerosene
- **VISE SDK (`vise.h`) & `ui_kit.luau`:** VISE 0.7.1 Runtime & UI Kit (`vise.gameui`, `ui_kit` runtime module).
- **ViceHook SDK:** `Copyright (c) 2026 Clancy` (MIT License) — GTA VI `1.0.2.1` native signature verification reference.
- **Kerosene (`peds` & `animations_data.inc` scenario metadata):** `Copyright (c) 2026 ACDevkit` (`https://github.com/ACDevkit/Kerosene`, MIT License) — scenarios (`native-asi/src/scenarios_table.inc` via Leonida Voices `anims.tsv`) and weapon labels (`native-asi/src/weapons_table.inc`).
