# HologramLib native read-only container preview

HologramLib v26.60.8’s stock `IContainerPreview` reads real container slots but reconstructs the displayed items from type, count, damage, name and lore. It does not send native `InventoryContent` for the preview window. Full TaCZ item tags therefore cannot survive the stock path, even when the chest screen appears. The [compatibility patch](native-preview-v26.60.8.patch) leaves the public header, ABI stamp, exports and official manifest unchanged. It changes the LeviLamina provider only; no GameMOD detour or new consumer ABI is needed.

The replacement reads the block actor’s main component container and uses the native `ItemStack::clone()` path. For double chests it checks the engine’s `BlockActorType::Chest` tag before reading the paired half, since Bedrock’s block actors lack the C++ RTTI required by `dynamic_cast`. It clears only the per-window network stack ID, not item data, and snapshots 27 or 54 slots (including empty slots). The provider keeps the snapshot in its existing menu registry, sends ordered `ContainerOpen` then native `InventoryContent` for the allocated window, and frees it through the normal close/disconnect/shutdown path. It rejects a stack request referencing the active preview before the engine can apply it. An explicit window ID must match; an ID-less LevelEntity reference matches only the live preview of that authenticated connection. The temporary carrier is a client-only block and never registers a real inventory/viewer. Non-preview menus use their existing paths. The preview path explicitly rejects non-primary split-screen clients because the upstream packet sink targets subclient zero.

## Install the matching binary

Download `HologramLib-GameMOD-<version>-windows-x64.zip` from [GameMOD-Tacz Releases](https://github.com/owoser/GameMOD-Tacz/releases). Install stock v26.60.8 first, stop the server, back up `mods/HologramLib/HologramLib.dll`, then replace only that DLL. Keep its original manifest, support files and configuration. There is no client-side HologramLib update. The matching `corresponding-source.tar.gz` is for reading or rebuilding, not installation.

## Build without deploying

Requirements: Windows x64, PowerShell 7, Git, `tar.exe`, xmake, clang-cl, Visual Studio 2022 Build Tools and Windows SDK. The recipe verifies the two download SHA-256 values before use:

| Input | Pin |
| --- | --- |
| [HologramLib](https://github.com/Ieckseyr/HologramLib/releases/tag/v26.60.8) | v26.60.8, commit `0d0ff626563c86a0f7d69a0c39e060c9fa0ecebf`; SHA-256 `A0D884286EAB81A5D06329E1C315B31D748CD668966D2083C2F7FE99D2518807` |
| [Bedrock protocol C++ SDK](https://github.com/EndstoneMC/bedrock-protocol/releases/tag/v0.4.6) | v0.4.6 Windows x86_64 MSVC 2022 asset; SHA-256 `45341E55DEBA6E392CC61D4519A205A7C52EBA4A36CF3BCA1C9689DB4F1F2AE9` |
| [LeviLamina xmake repository](https://github.com/LiteLDev/xmake-repo) | Server SDK `26.60.10`; the verified build used repository commit `34561d74ca6fb6e9f2da564ee9d89a666a793c97` |

From the GameMOD workspace root:

```powershell
pwsh -NoProfile -File compat/hologramlib/build-native-preview.ps1 -StageOnly
pwsh -NoProfile -File compat/hologramlib/build-native-preview.ps1 -Jobs 8
# For diagnosis, build with HologramLib packet/menu diagnostic logging compiled in:
pwsh -NoProfile -File compat/hologramlib/build-native-preview.ps1 -Diagnostics -Jobs 8
```

`-StageOnly` downloads, verifies, extracts and checks/applies the patch without building. `-LeviLaminaRepo <directory>` selects an existing checkout of the xmake package repository (use the commit above to match validation); otherwise the upstream repository is used. The default release build disables diagnostics. The script keeps source, dependencies, configuration and outputs under the ignored `.stage` directory; it never starts a server, installs the DLL, or touches another project’s build directory.

The artifact is `.stage/HologramLib-0d0ff626563c86a0f7d69a0c39e060c9fa0ecebf/HologramLib.dll`. Use it with the **original v26.60.8** mod manifest (`name: HologramLib`, `entry: HologramLib.dll`, `version: 26.60.8`, `apiVersion: 0x012B00`, `abiStamp: 2`) and original support files. Do not substitute modpacker metadata synthesized from a git-less source archive. The generated PDB is for debugging and is not required by the server. Keep the original DLL for rollback and swap only on a stopped instance.

## Licensing

The container/build changes are in the upstream MIT-licensed portion. See the preserved [upstream notice](LICENSE-HologramLib.txt) and [original repository license](https://github.com/Ieckseyr/HologramLib/blob/v26.60.8/LICENSE). The complete DLL still includes upstream floating-text code derived from [Phantom](https://github.com/GroupMountain/Phantom), covered by LGPL-3.0. Distributing the complete DLL requires the copyright and license notices, corresponding sources (pinned upstream plus this patch and build instructions), and the ability to replace/rebuild the LGPL portion. Include the [LGPL-3.0 text](https://www.gnu.org/licenses/lgpl-3.0.txt) and [GPL-3.0 text](https://www.gnu.org/licenses/gpl-3.0.txt) referenced by upstream. Bedrock Protocol’s MIT notice is included in the SDK archive at `share/licenses/bedrock-protocol/LICENSE` and must be preserved when redistributing the linked binary. This directory does not distribute the built DLL.
