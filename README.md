# Warp Star Native

Kirby Air Riders running natively on Android. No emulator: the game's own code runs on the phone's processor and its graphics are drawn through Vulkan.
On a dual-screen handheld like the AYN Thor, the second screen is part of the game.

| | |
|---|---|
| **Dual screen** | `WarpStarNative-1.0.1-dual-screen.apk`: the map, menus, timer and pickers move to the lower screen, and you can touch them |
| **Single screen** | `WarpStarNative-1.0.1-single-screen.apk`: the whole game on one screen |

**Download both from the [latest release](https://github.com/Jreese702/Warp-Star-Native/releases/latest).** Both are the same app underneath. Installing one over the other keeps your saves and files.

> [!IMPORTANT]
> **Bring your own game.** There is no game in these downloads and no way to get one here. You need your own copy of Kirby Air Riders (Switch 2, version 1.3.3), dumped from your own console.
> The files you make from it are for your own device: please don't share them, and don't ask for them in issues.

## Set up

**1. Prepare your game on a computer (once).** This converts your own dump into files the app can use. It needs the source code of this project, Python 3.11 or newer, and about 80 GB of free space. The shaders are the slow part.

```
python scripts/build_android_from_nsp.py --setup
python scripts/build_android_from_nsp.py "<folder with your dump>" --no-push
python scripts/make_warp_pack.py "<that folder>/040077201BE50000_build"
```

You get two files: `WarpStar-GamePack.zip` (about 2.4 GB) and `RomFS.img` (about 20 GB). The last command prints where they are.

**2. Copy both files to your handheld**, anywhere you like. Keep `RomFS.img` there afterwards: the app reads it in place, so it doesn't take up space twice. The pack can be deleted once it is imported.

**3. Install one of the two apps, open it and press Import files.** Pick both files at once.

**4. Press Play.** Tick **Quick start** to go straight into the game next time. To get back to the start screen, open the ≡ menu in the game or hold the app's icon.

### Frame generation (optional)

If you own [Lossless Scaling](https://store.steampowered.com/app/993090/Lossless_Scaling/) on Steam, copy `Lossless.dll` from its folder on your PC to the handheld, press **Add Lossless.dll**, and turn the switch on. An extra frame is shown between every two of the game's. The file isn't included here.

## Good to know

- Made for and tested on the **AYN Thor** (Snapdragon 8 Gen 2). It should start on other arm64 devices with Android 10 or newer and a Vulkan GPU, but those are untested.
- The app uses the same package name as DroidPlay (`org.nxnative.android`). If you have DroidPlay installed, back up your saves and uninstall it first.
- Online play is not supported.
- Back up your saves from the start screen now and then.

## Credits and licences

Warp Star Native is built on [DroidPlay Core](https://github.com/enjoyerofslop/droidplay-core), which grew out of [nxnative](https://github.com/seedds/nxnative) by seedds and [nxnative-android](https://github.com/RogelioLB/nxnative-android) by RogelioLB (MIT). None of this would exist without them.

Frame generation uses [lsfg-vk](https://github.com/PancakeTAS/lsfg-vk) by PancakeTAS and contributors, by way of the Eden Emulator project (GPL-3.0-or-later), so the apps as a whole are released under the **GPL-3.0**. The licence texts are in [LICENSE-GPL-3.0.txt](LICENSE-GPL-3.0.txt) and [LICENSE](LICENSE) (MIT, for DroidPlay Core's own code). Each third-party part keeps its own licence: see [dm/third_party](dm/third_party/README.md).

DroidPlay Core's own README, with everything about the engine underneath, is kept as [README-DroidPlay-Core.md](README-DroidPlay-Core.md).

Not affiliated with Nintendo, HAL Laboratory, Sora or Lossless Scaling. Kirby Air Riders belongs to its owners.
