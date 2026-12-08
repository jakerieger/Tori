<p align="center">
    <img alt="banner" src="Docs/banner.png"/>
</p>

---

**Tori** is an open source BitTorrent client for Windows and Linux written in C++. It implements its own BitTorrent API and
utilizes [XenUI](https://github.com/jakerieger/XenUI) for the GUI.

![](Docs/screen.png)

## Releases

Pre-compiled binaries of Tori are available from the [releases](https://github.com/jakerieger/Tori/releases/latest)
section of this repo.

## Building

### Windows

#### Requirements

- Windows 10 version 1903 or later, x64
- Visual Studio 2022 or later with the **Desktop development with C++** workload (MSVC and the Windows SDK)
- CMake 3.26 or later and Ninja (both ship with Visual Studio)

#### Build steps

Run these from an **x64 Developer Command Prompt for VS**, or any shell where `vcvars64.bat` has been run:

```bash
cmake --preset debug
cmake --build --preset debug
```

Use the `release` preset for an optimized build (`RelWithDebInfo`). Output goes to `build/<preset>/bin`.

Run the tests:

```bash
ctest --test-dir build/debug --output-on-failure
```

### Linux

#### Requirements

- GCC 13 or Clang 17 or later, CMake 3.26 or later and Ninja
- OpenSSL 3, and [XenUI's dependencies](https://github.com/jakerieger/XenUI#linux): SDL 3.2 or later (Ubuntu 25.04 or
  later), HarfBuzz, FreeType, fontconfig and libunibreak, with a driver that supports OpenGL 3.3

On Debian and Ubuntu:

```bash
sudo apt install build-essential cmake ninja-build libssl-dev libsdl3-dev libharfbuzz-dev libfontconfig-dev libfreetype-dev libunibreak-dev
```

#### Build steps

```bash
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --test-dir build/linux-debug --output-on-failure
```

Use `linux-release` for an optimized build. Programs go to `build/<preset>/bin` and libraries to `build/<preset>/lib`.

To install Tori with a desktop entry that registers it for `.torrent` files and `magnet:` links:

```bash
cmake --install build/linux-release --prefix ~/.local
```

Tori keeps its torrents and settings in `$XDG_STATE_HOME/tori` (`~/.local/state/tori`), and `%LOCALAPPDATA%\Tori` on
Windows. Set `TORI_STATE_FOLDER` to use another folder.

## License

Tori is licensed under the [Apache 2.0](LICENSE) license.