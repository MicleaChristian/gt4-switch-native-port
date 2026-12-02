# GT4 Switch — reference look (public)

Use these **public** references when judging Album shots. Do **not** rip ISO frames or redistribute copyrighted game assets. Agents never claim device visuals without owner Album evidence.

## Public URLs

| Source | URL | Notes |
|---|---|---|
| Wikipedia — Gran Turismo 4 | https://en.wikipedia.org/wiki/Gran_Turismo_4 | Overview, release, screenshots policy per Wikimedia |
| Box art (Wikimedia FilePath) | https://en.wikipedia.org/wiki/Special:FilePath/Gran_Turismo_4.jpg | Saved locally: `export/switch-gpu/logs/reference/gt4-boxart-enwiki.jpg` |
| GameFAQs image gallery | https://gamefaqs.gamespot.com/ps2/561066-gran-turismo-4/images | Public gallery; do not rip ISO |
| GameFAQs boxes | https://gamefaqs.gamespot.com/ps2/561066-gran-turismo-4/boxes/53690 | Box / packaging reference |
| URL scratch (fetch attempt) | `export/switch-gpu/logs/reference/url-scratch.txt` | Same links for coordinator tooling |

## Expected look by scene

| Scene | Expected (faithful reference) | vs recent Album FAIL modes |
|---|---|---|
| Title / menus | Photographic / cinematic backgrounds; sharp UI text and logos | UI may look OK while BG is white static / shredding — that is still FAIL |
| World Circuits / GT Mode hub | Track thumbnail strip + readable labels; hub BG cinematic, not noise | Nordschleife/Laguna/Tsukuba/FISCO/Infineon: thumbnails OK-ish but BG static/void (FISCO black center) = BG FAIL |
| Car select / dealership | Lit **3D car** + showroom/environment; 2D chrome (NORMAL, logos, thumbnails, cursor) on top | 2D UI alone over black void / missing car = FAIL (Confirmed with `depth=off`) |
| Race view | Track, car, sky, HUD coherent; not interlaced shredding as the main plate | Treat shredding/static as open BG/present defect until Album PASS |

## How to read Switch Album vs candidate

1. Confirm the **on-screen build ID** stamp (from batch N onward): top-left dark bar + cyan text, e.g. `NX-2026-11-13-N efa86b4b`. Album without an ID is ambiguous across candidates.
2. Half-scanout / `gpu_scanouts` metrics **PASS** does **not** equal visual BG **PASS**.
3. Compare BG to photographic reference; white horizontal static or black void under OK UI is Confirmed FAIL for the BG goal.
4. Car-select: if only 2D chrome shows and the car/BG stay black with `depth=off`, record as known symptom — do not re-enable `depth_available=true` without a safe path.
