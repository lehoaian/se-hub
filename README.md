# SE Hub — Save Editor for Nintendo Switch

**Edit your Nintendo Switch game saves right on the console.** SE Hub is a free, open-source homebrew app (.nro)
that lists, installs and updates the SE save editors — no PC, no save export/import needed.

| Game | Save editor | What you can edit | Status |
|---|---|---|---|
| The Legend of Zelda: Breath of the Wild (BotW) | BotW SE | Hearts, stamina, Rupees, horses, inventory (add/remove any item), teleport, shrine & Korok map pins, quests | Released |
| The Legend of Zelda: Tears of the Kingdom (TotK) | TotK SE | Up to 40 hearts, stamina, Zonai battery, Rupees, horses, inventory with Fuse & modifiers, 999 Zonai devices, Sky/Surface/Depths pins | Released |
| Diablo II: Resurrected (D2R) | D2R SE | Level, stats, gold, items (runes, gems, weapons, armor), skill trees & respec, waypoints, difficulty unlocks, stash sorting | Released |
| Diablo III: Eternal Collection | D3 SE | Characters, gear, materials | Coming soon |
| Xenoblade Chronicles 3 | XC3 SE | Level, class rank, Soul Tree, class unlocks, gems, accessories, Gold, Nopon Coins, Ether Cylinders | Coming soon |
| Persona 5 Royal (P5R) | P5R SE | Personas (level, stats, skills, traits), Confidants, social stats, Yen, items | Coming soon |
| Monster Hunter Stories 2 | MHS2 SE | Monsties (level, 3×3 gene board, Rainbow genes), Rider level, Zenny, items | Coming soon |
| Fire Emblem: Three Houses (FE3H) | FE3H SE | Gold, items, students | Coming soon |

New games are added to the list automatically (no SE Hub update needed). Website: https://se.lehoaian.com

Keywords: Switch save editor, save edit, savegame editor, save hack, Zelda save editor, BotW save editor,
TotK save editor, Diablo 2 save editor, D2R save editor, homebrew, Atmosphere, CFW.

## Features

- Reads the app list from `catalog/apps.json` in this repository (raw GitHub), keeps a copy on the SD card
  (`sdmc:/switch/se-hub/`) and uses it when offline.
- Shows which apps are installed (version read from each `.nro`) and which games are on the console.
- Downloads an app `.nro` together with its `.nro.sig`, checks the Ed25519 signature against the public key in
  `source/update_key.h`, and only then writes it to the SD card. A file with a bad signature is never written.
- Updates itself the same way.
- Vietnamese by default, English selectable (`−` button).

Controls: D-pad move · A details / download · Y refresh · L/R filter · ZL update SE Hub · B exit.

## Build

Needs [devkitPro](https://devkitpro.org) with `switch-dev` and the portlibs `switch-sdl2`, `switch-sdl2_ttf`,
`switch-sdl2_image`, `switch-curl`.

```sh
make            # -> se-hub.nro
sh test/run_tests.sh   # PC tests (gcc): catalog parser, version compare, .nro version reader, signature check
```

Copy `se-hub.nro` to `sdmc:/switch/` and start it from the Homebrew Menu (open the menu from a game, holding R,
for full memory and network access).

## Catalog format

```json
{"v":1, "base":"https://raw.githubusercontent.com/lehoaian/se-hub/main/catalog/",
 "hub":{"version":"1.0.0","nro":"<url>","sig":"<url>","size":123},
 "apps":[{"id":"botw","name":"BotW SE","status":"released|beta|soon",
   "desc":{"vi":"...","en":"..."}, "version":"0.6.17","size":2345678,
   "nro":"<url>","sig":"<url>","path":"sdmc:/switch/botw-se.nro",
   "titles":["01007EF00011E000"], "icon":"img/botw/icon.jpg",
   "shots":{"vi":["img/botw/1_vi.jpg"],"en":[]}}]}
```

`icon` and `shots` are relative to `base`. `path` must be `sdmc:/switch/<name>.nro`.

## Third-party components

| Component | Where | Licence |
|---|---|---|
| Monocypher (Ed25519 signature check) | `source/third_party/monocypher*.{c,h}` | BSD-2-Clause **or** CC0-1.0 (see `source/third_party/LICENCE.md`) |
| Be Vietnam Pro font (Regular, SemiBold, Bold) | `romfs/fonts/` | SIL Open Font License 1.1 (see `romfs/fonts/OFL.txt`) |
| SE icon | `icon.jpg`, `romfs/se_icon.png` | project artwork, MIT with this repository |

Linked from devkitPro at build time (inside the `.nro`, not in this repository): libnx (ISC), SDL2, SDL2_ttf,
SDL2_image (zlib), FreeType (FreeType License), HarfBuzz (MIT), libpng (libpng License), libjpeg-turbo
(IJG / BSD-3-Clause), libwebp (BSD-3-Clause), zlib (zlib), bzip2 (bzip2 License), libcurl (curl License),
Mesa (MIT).

App icons and screenshots under `catalog/img/` belong to the SE apps they show.

---

## Tiếng Việt

**Sửa save game Nintendo Switch ngay trên máy.** SE Hub là app homebrew miễn phí, mã mở, để xem, tải và cập nhật các
app SE sửa save: Zelda Breath of the Wild (BotW), Tears of the Kingdom (TotK), Diablo II Resurrected (D2R); sắp có
Diablo III, Xenoblade 3, Persona 5 Royal, Monster Hunter Stories 2, Fire Emblem Three Houses. Không cần máy tính,
không cần xuất / nhập save.

Từ khóa: sửa save Switch, edit save, hack save, chỉnh save Zelda, sửa save BotW, sửa save TotK, sửa save Diablo 2.

- Đọc danh sách app từ `catalog/apps.json` của repo này, lưu bản sao trên thẻ nhớ để dùng khi không có mạng.
- Cho biết app nào đã cài (đọc phiên bản trong file `.nro`) và máy có game nào.
- Tải file `.nro` kèm `.nro.sig`, kiểm chữ ký Ed25519 rồi mới ghi vào thẻ nhớ; sai chữ ký thì không ghi.
- Tự cập nhật theo cùng cách.
- Mặc định tiếng Việt, đổi sang tiếng Anh bằng nút `−`.

Build: cài devkitPro (`switch-dev`, `switch-sdl2`, `switch-sdl2_ttf`, `switch-sdl2_image`, `switch-curl`) rồi chạy
`make`. Test trên PC: `sh test/run_tests.sh`. Giấy phép: MIT (file `LICENSE`); thành phần bên thứ ba giữ giấy phép
riêng như bảng trên.
