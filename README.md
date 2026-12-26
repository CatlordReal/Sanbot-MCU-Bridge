# sanbot-mcu-bridge

A C++ library and CLI to control the Sanbot Elf S1-B2 humanoid robot over USB, bypassing the original Android controller.

## Quick start

First, install the CLI. Then, you can list, describe, and test.

```sh
cd core
./install-cli.sh
./smb commands
./smb list-all-commands
./smb list-all-commands PeripheralControl
./smb describe-command wheel
./smb --test --debug send-command wheel mode=distance direction=forward speed=50 distance=1000
```

Commands come from `mcu-command-database/sanbot_mcu_commands.sqlite`. Use
`commands` to list them and `describe-command NAME` to see the accepted fields.
Use `list-all-commands` to list categories, then pass a category name to see
each command and its description.
Browse the [command catalogue](docs/Command-Catalogue.md) for names, accepted
arguments, and known named values without using SQL.

Check whether the CLI can claim a USB endpoint:

```sh
./smb take-control
```

The claim is released when the command exits. Send commands and the listener
claim endpoints in their own processes.

To listen for incoming packets, you can start the listener:

```sh
./smb listen
./smb listen 30
```

It runs until terminated, unless you pass a timeout.

### Command examples

Locomotion:

```sh
./smb send-command wheel mode=distance direction=forward speed=50 distance=1000
./smb send-command wheel mode=relative direction=left speed=40 angle=90
./smb send-command wheel mode=timed direction=turn-left time=1000 degree=90
./smb send-command wheel mode=no-angle direction=right-translation speed=40 time=1000 isCircle=0
./smb send-command wheel mode=no-angle direction=stop speed=0 time=0 isCircle=0
```

Lights:

```sh
./smb torch on
./smb torch off
./smb torch restore 5
./smb led all on
./smb led left-arm blue
./smb led right-arm flicker-red 2 0
./smb led left-ear purple
./smb led head 0x18 2 0
./smb send-command LEDLightCommand whichLight=1 switchMode=on led_rate=5 led_random_number=0
./smb send-command LEDLightCommand whichLight=left-hand switchMode=blue led_rate=0 led_random_number=0
./smb send-command WhiteLightCommand switchMode=on
./smb send-command SetWhiteBrightness setWhiteBrightness=restore brightness=5
./smb send-command SetWhiteBrightness brightness=5
./smb send-command QueryWhiteBrightness
```

See `docs/Lights-And-Face-Modes.md` for notes on how to use the original torch toggle (WhiteLightCommand).

Face modes:

```sh
./smb face 1
./smb face 20
./smb send-command LiliNormalExpression expression_type=face-1
```

Projector and speaker:

```sh
./smb projector on
./smb projector off
./smb projector query
./smb speaker on
./smb speaker off
./smb send-command ProjectorCommand switchMode=on
./smb send-command SpeakerCommand switchMode=on
```

See `docs/Projector-Audio-And-Motions.md` for projector notes.
Battery:

```sh
./smb send-command QueryBatteryCommand battery=0 currentBattery=0
./smb send-command BatteryTemperatureCommand temperature=0
./smb send-command AutoBatteryCommand switchMode=on threshold=20
./smb send-command AutoBatteryCommand switchMode=off
```

The same examples are available from the binary:

```sh
./smb help
./smb examples
```

## The project

**This project is currently in development - it's not ready yet!**

It aims to create a comprehensive and easy-to-use CLI and library to control the Sanbot Elf S1-B2 from (almost) any device, fully bypassing the original Android board. This will be used in a project of mine called Sunny-Sanbot, which you can find on my GitHub profile.

## Roadmap

- [x] Working packet send/receive to MCUs
- [x] Database-backed command catalogue exposed to the CLI/library
- [ ] Hardware-test most database-backed commands
- [ ] Audio & Camera bridge
- [x] C++ library with installable CMake targets

## C++ library

Requires CMake 3.16+, a C++20 compiler, and SQLite3 development headers. USB and
the CLI also require libusb development headers and pkg-config.

```sh
# macOS
brew install cmake pkg-config sqlite libusb
# Debian / Ubuntu
sudo apt install build-essential cmake pkg-config libsqlite3-dev libusb-1.0-0-dev
```

From the repository root, build and install to a prefix you control.

```sh
cmake -S core -B build -DCMAKE_INSTALL_PREFIX="$PWD/build/install"
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build

cmake -S core/examples -B build/example -DCMAKE_PREFIX_PATH="$PWD/build/install"
cmake --build build/example
./build/example/sanbot-example
```

In your own CMake project, use `find_package(SanbotMCU CONFIG REQUIRED)`.
Link `Sanbot::Core` for catalogue lookup and offline packet building. Add
`COMPONENTS Usb` to `find_package` and link `Sanbot::Usb` for USB and the
core API. Set `SANBOT_BUILD_USB=OFF` and
`SANBOT_BUILD_CLI=OFF` for a SQLite-only build. The same targets are available
through `add_subdirectory(path/to/Sanbot-MCU-Bridge/core)` in a source checkout.

`SanbotMCU_DATABASE` is the installed SQLite path exposed by CMake. Pass that
path, or a compatible database of your choice, to `sanbot::CommandDatabase`.
The installed CLI looks for the database under its install prefix. Use
`--db PATH` or `SANBOT_MCU_COMMAND_DB` to override it.

The [C++ example](core/examples/main.cpp) builds a projector status query
entirely offline. Its explicit `--usb` option claims the device and sends the
query through `SanbotUsbManager`. One manager owns the USB interfaces and
releases them on destruction. Use one owner thread for sends and listener
lifecycle calls. Listener callbacks receive raw USB chunks on a worker thread.
Callbacks must return promptly. Call `stopListener()` from the owner thread
to join the worker and report any callback exception. Keep the manager alive
until the worker has joined.

`send()` waits for USB transfer completion and throws on failure. USB
completion alone does not confirm MCU execution. Use `takeControl()` to check
for at least one claimable endpoint before sending. For a packet without a
database route, explicitly pass `SanbotUsbManager::Target::Head`, `Bottom`,
or `Both`. A send to both endpoints can succeed on one and fail on the other.
Destruction releases USB resources without issuing movement or stop commands.
Continuous movement and stop behavior require hardware verification.

## Notes from the dev

The sources for algorithms, addresses and commands are private, since I can't publish them as they're not open source (I pulled it from the firmware such that it's legal for me to reference where necessary but not use or share).

Some number of docs were partially or fully written by ChatGPT Codex. In the majority of cases, I wrote vague notes on what I did, and it compiled it into something that other people could read.

This library had a Python predecessor. For more info, see docs/History.md.

## License

This repository is currently unlicensed.
You may view the code, but you do not have permission to use, modify, or redistribute it outside GitHub.
