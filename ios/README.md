# CemuCore for iOS and iPadOS

This folder generates an Xcode project with one product, `CemuCore.framework`. It contains the Cemu core with the Metal renderer and an Objective-C bridge that Swift can use directly. It has no UI.

## Generate

You need a Mac with Xcode 16 or later and CMake 3.25 or later (`brew install cmake`). In the Cemu folder run:

```sh
cmake -P ios/generate.cmake
```

The first run downloads the dependencies (about 150 MB, pinned by checksum). The submodules in `dependencies/` are not needed.

Run the command again after adding source files or changing CMake options. Keep `build` where it is, because the project uses absolute paths. To set options, first run `cmake -S ios -B build -G Xcode -DOPTION=value`, then the command above.

Always finish with `generate.cmake`. Plain CMake gives `CemuCore.framework` a new random identifier each time, which breaks the link entry in the host project and can cause `Undefined symbol: _OBJC_CLASS_$_CemuEmulator`. The script keeps the identifier fixed. If you see that error, remove `CemuCore.framework` from the target's list and add it again.

| Option | Default | Meaning |
|---|---|---|
| `CEMU_IOS_SUFFIX` | `-cemu` | Appended to the product name of every static library (`libfmt-cemu.a`) |
| `CMAKE_OSX_DEPLOYMENT_TARGET` | `16.5` | Minimum iOS version |
| `CEMU_IOS_BUNDLE_ID` | `info.cemu.CemuCore` | Bundle identifier of the framework |
| `CEMU_IOS_OPTIMIZE_DEBUG` | `ON` | Uses `-O2` in Debug, because unoptimised builds are unusably slow |
| `CEMU_IOS_LTO` | `OFF` | Link time optimisation in Release |

Only the names of the libraries change. The one product your app embeds is `CemuCore.framework`, and it exports only its Objective-C classes, so the fmt, zlib or curl inside it cannot clash with copies in your app.

The project also always compiles against the library headers it downloaded, even if Homebrew or the host project provides other versions. After replacing the `ios` folder with a newer version, run the generate command again.

## Embed

1. Drag `build/CemuCore.xcodeproj` into your project's navigator.
2. In your app target, under General > Frameworks, Libraries, and Embedded Content, add `CemuCore.framework` and choose **Embed & Sign**.
3. Set "Supported Destinations" to iPhone and iPad. The simulator is not supported.
4. Add the entitlements below.

Both projects need the same configuration names. `CemuCore` has `Debug` and `Release`.

If you prefer a prebuilt framework, build it once and drag in the result:

```sh
xcodebuild -project build/CemuCore.xcodeproj -target CemuCore -configuration Release -sdk iphoneos
```

### Entitlements

| Entitlement | Why |
|---|---|
| `com.apple.developer.kernel.extended-virtual-addressing` | Required. Cemu reserves about 6 GB of address space. Booting fails with `CemuError.addressSpace` without it. |
| `com.apple.developer.kernel.increased-memory-limit` | Strongly recommended, otherwise iOS ends the app in larger games. |
| `get-task-allow` | Needed for JIT. Development builds already have it. |

To let users copy games in with the Files app, set `UIFileSharingEnabled` and `LSSupportsOpeningDocumentsInPlace` to `YES` in Info.plist.

### JIT

iOS only lets an app run generated code while a debugger or JIT enabler is attached. Running from Xcode is enough on most versions. `CemuEmulator.isJITAvailable` tells you the state.

- With `cpuMode = .automatic` the recompiler is used if JIT is available, otherwise the interpreter, which is much slower. See below.
- From iOS 26 on, automatic mode always uses the interpreter, because many devices have extra restrictions on generated code that an app cannot detect. Set `cpuMode = .recompiler` yourself to use JIT there. If the device does not allow it, iOS ends the app.

### Interpreter

Without JIT, Cemu runs PowerPC code in a cached interpreter (`core/CachedInterpreter.cpp`). Every instruction is decoded once into a table, and each handler jumps straight to the next one. It needs no executable memory, so it works without a debugger and on every iOS version.

- In synthetic loops on an x86 test machine it ran about 2 to 3 times as fast as Cemu's original interpreter. It has not been measured on an iPhone or iPad or with a real game. It is still far slower than JIT, so expect demanding games to stay too slow.
- The table reserves 1 GB of address space. Only the parts for code that has run use memory, 8 bytes for each PowerPC instruction plus rounding to whole pages.
- Games that write new code at runtime without telling the system fall back to the original interpreter for that code.
- `log.txt` contains "Using cached interpreter" when it is active.

## Use

```swift
import CemuCore
import GameController
import MetalKit

let emulator = CemuEmulator.shared

// 1. Create the folders (Documents/Cemu by default). Always first.
try emulator.initializeFolders(at: nil)

// 2. List the games
let games = try await emulator.installedGames()

// 3. Hand over the MTKView, once it is in the view hierarchy and has a size
try emulator.setRenderingView(metalView)

// 4. Boot
try await emulator.boot(games[0])

// 5. Input
emulator.input.setButton(.a, pressed: true, forPlayer: 0)
emulator.input.setStick(.left, x: 0.5, y: -1, forPlayer: 0)
```

`CemuEmulator` belongs on the main thread. `CemuInput` can be called from any thread.

### Physical controllers

```swift
func attach(_ pad: GCExtendedGamepad, player: Int) {
    let input = emulator.input
    func bind(_ source: GCControllerButtonInput?, _ button: CemuButton) {
        source?.pressedChangedHandler = { _, _, pressed in
            input.setButton(button, pressed: pressed, forPlayer: player)
        }
    }
    // Nintendo layout: A is on the right, B at the bottom
    bind(pad.buttonB, .a); bind(pad.buttonA, .b)
    bind(pad.buttonY, .x); bind(pad.buttonX, .y)
    bind(pad.leftShoulder, .l); bind(pad.rightShoulder, .r)
    bind(pad.leftTrigger, .zl); bind(pad.rightTrigger, .zr)
    bind(pad.buttonMenu, .plus); bind(pad.buttonOptions, .minus)
    bind(pad.dpad.up, .up); bind(pad.dpad.down, .down)
    bind(pad.dpad.left, .left); bind(pad.dpad.right, .right)
    bind(pad.leftThumbstickButton, .leftStick)
    bind(pad.rightThumbstickButton, .rightStick)

    pad.leftThumbstick.valueChangedHandler = { _, x, y in
        input.setStick(.left, x: x, y: y, forPlayer: player)
    }
    pad.rightThumbstick.valueChangedHandler = { _, x, y in
        input.setStick(.right, x: x, y: y, forPlayer: player)
    }
}
```

Call `resetPlayer(_:)` when a controller disconnects. Player 0 starts as a GamePad. Other players are connected with `setControllerType(_:forPlayer:)`.

### Folders

```
Documents/Cemu/
  games/         .wud, .wux, .wua, .wuhb or extracted games
  mlc01/         installed titles, updates, DLC and saves
  graphicPacks/
  keys.txt       disc keys, only for encrypted images
  settings.xml
  log.txt
Library/Caches/Cemu/   shader cache
```

## Limitations

- An A14 or M1 GPU, or newer, is required.
- Block compressed textures are decoded on the CPU on GPUs without BC support. Games that copy between compressed and uncompressed textures can show wrong graphics there.
- The microphone, camera, NFC and motion input are not connected.
- The core still ends the process in a few fatal error cases, as it does on the desktop.
- Stopping and booting again in one process works in principle, but upstream Cemu does not fully clean up. Restart the app after a few games.

## Layout

| Path | Content |
|---|---|
| `CMakeLists.txt` | The project |
| `cmake/` | Dependency versions, answered feature checks, find modules |
| `bridge/include/CemuCore/` | Public headers |
| `bridge/` | Bridge implementation |
| `audio/cubeb_ios.mm` | Audio output through RemoteIO, behind the part of the cubeb API that Cemu uses |
| `core/` | iOS code for the Cemu core: cached interpreter, fibers, thread priorities, Metal layer and texture handling |

## How the iOS code is kept separate

- All iOS code is in this folder. Cemu's own CMake files do not refer to it.
- `src/` contains only short hooks inside `#ifdef CEMU_PLATFORM_IOS`. No original line is removed, so other platforms compile exactly the original code.
- `core/CemuIOS.h` defines `CEMU_PLATFORM_IOS` and declares everything the hooks call. This project compiles it ahead of every Cemu source file.
- `FiberIOS.cpp` and `MetalLayerHandleIOS.cpp` are compiled instead of `FiberUnix.cpp` and the macOS Metal layer files, through `cemu_replace_sources()` in `CMakeLists.txt`.

To list all hooks: `grep -rn CEMU_PLATFORM_IOS src`. They were made for Cemu commit `f1e764ea`.
