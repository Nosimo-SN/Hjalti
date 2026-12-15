# Third-party notices

Canine Drives (`CanineDrives.dll`), its source code, the SkyrimNet layer, the OAR configs and the build tools are licensed
under the GNU General Public License v3.0 or later (see `LICENSE`). The assets listed under *Assets* below are **not**
covered by that licence: they are separate works shipped alongside the code and stay under their authors' terms.

## Code

The DLL statically links the components below; their license terms follow.

| Component | License |
|---|---|
| CommonLibSSE-NG (alandtse `ng`) | GPL-3.0-or-later with Modding Exception and GPL-3.0 Linking Exception |
| spdlog | MIT |
| {fmt} | MIT (with an exception for embedded object code) |
| DirectXTK | MIT |
| rapidcsv | BSD-3-Clause |
| xbyak | BSD-3-Clause |

rapidcsv and xbyak are build dependencies of CommonLibSSE-NG and are listed for completeness.

Magelight UI's API headers (`include/MagelightUI_API.h`, `include/MagelightUI_Mod.h`) are compiled in under the MIT
licence:

```
MIT License

Copyright (c) 2026 Severause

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

The source repository also carries SkyrimNet's plugin API headers (`include/SkyrimNet/`, MIT, Fateless.Ai;
licence in `include/SkyrimNet/LICENSE`). They are compiled into the DLL as declarations only.

## Assets (not GPL)

| Files | Based on | Terms |
|---|---|---|
| `SN_Dog.esp` | Records built on Skyrim and Dawnguard data (© Bethesda Softworks) | Free to use and patch, with credit. Requires the game. |
| Sphere mesh and textures (`meshes\CanineDrives\Sphere\`, `textures\CanineDrives\Sphere\`) | Vanilla Dwemer assets (© Bethesda Softworks), reworked by script | Distributed for use with Skyrim only, under Bethesda's modding terms. |
| Default husky meshes and textures (`meshes\Actors\Hjalti\`, `textures\Actors\Hjalti\`) | The vanilla Dawnguard husky (© Bethesda Softworks) | Distributed for use with Skyrim only, under Bethesda's modding terms. |
| Animations (`meshes\actors\canine\animations\OpenAnimationReplacer\Canine Drives\`, and the player's toss under `meshes\actors\character\`) | Made by script from the vanilla skeletons and clips (© Bethesda Softworks) | Distributed for use with Skyrim only, under Bethesda's modding terms. |
| Sounds (`Sound\FX\CanineDrives\`) | Generated with ElevenLabs (elevenlabs.io) | Non-commercial use only. |

Not included or redistributed: SkyrimNet itself, SKSE, and Skyrim.
