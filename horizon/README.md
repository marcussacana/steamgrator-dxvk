# DXVK for Steamgrator on the Switch 2

The branch `horizon` is DXVK with the changes [Steamgrator-Switch](https://github.com/marcussacana/Steamgrator-Switch) needs.
This folder has the build of its Direct3D DLLs.

| File | What it builds |
| --- | --- |
| `build.sh` | DXVK: ARM64EC for 64-bit games, and x86 (`ARCH=i386`) for 32-bit ones |
| `build-vkd3d.sh` | [vkd3d-proton](https://github.com/HansKristian-Work/vkd3d-proton) at `212991fc`, for Direct3D 12, with `vkd3d-local-share.patch` |
| `build-nvapi.sh` | [DXVK-NVAPI](https://github.com/jp7677/dxvk-nvapi) at `f9fdf268` (v0.9.2), an optional module of the app |

They need [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) 20261202 in the `PATH`, meson and ninja. Clone everything with
submodules:

```sh
git submodule update --init --recursive
horizon/build.sh
ARCH=i386 horizon/build.sh
```

On the SD card, the ARM64EC DLLs go to `steamgrator/prefix/drive_c/windows/system32` and the x86 ones to `syswow64`. The two of
vkd3d-proton go to `steamgrator/wine/lib/wine/aarch64-windows`.

`d3d11.dll` and `dxgi.dll` must come from the same build.

DXVK is under the zlib license, vkd3d-proton and its patch under the LGPL 2.1, and DXVK-NVAPI under the MIT license.
