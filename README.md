# Nythera Files

A native Wayland file manager written in C++, built around the Nythera design philosophy.

Nythera Files started because I couldn't quite find a file manager that combined everything I liked about the existing options.

Dolphin has fantastic functionality, COSMIC Files has a lovely interface, and Thunar has plenty of practical touches. But none of them were quite what I wanted.

So naturally, instead of settling for one, I decided to build my own 🤣

Originally developed as part of [Nythera Shell](https://github.com/Nythera-Dev/Nythera-Shell), Files has since grown into a standalone application using the shared [NytheraLib](https://github.com/Nythera-Dev/NytheraLib) rendering and UI infrastructure.

**Nythera Shell is not required to run it.**

## A Note on Development

Like Nythera Shell, **Nythera Files is largely vibe coded.**

I'm learning to code, but C++ isn't something I can write confidently myself. The ideas, design direction and decisions are mine, while much of the implementation is AI-assisted.

I'm not claiming to be an experienced developer, or that the code is perfect. I'm building something I want to use, learning along the way and trying to keep it maintainable.

And yes, it's already grown considerably beyond what I originally planned 😂

## Screenshots

### List View

<img width="1513" height="853" alt="image" src="https://github.com/user-attachments/assets/b37a000b-7735-404b-b8f7-17e0714f8be4" />

### Grid View

<img width="1516" height="855" alt="image" src="https://github.com/user-attachments/assets/e5c72c5f-fc90-4136-8858-a29d879289ce" />

## What Can It Do?

Nythera Files is designed to be a fully featured everyday file manager, combining a native Wayland interface with flexible browsing, powerful file management and extensive customisation.

It supports list, grid and column views, tabbed and split-pane browsing, advanced search, archive management and integrated file tools.

The focus is on bringing useful functionality together in a cohesive application without compromising its visual identity.

## Appearance & Theming

Nythera Files shares the same general design language as Nythera Shell: dark surfaces, crimson accents, subtle effects and custom branding.

The interface uses native rendering through NytheraLib rather than depending on GTK or Qt for its application UI.

The aim is to make something visually distinctive without sacrificing the functionality expected from a file manager.

Files can follow Nythera Shell's appearance settings or be themed independently.

My colour scheme shouldn't have to be everyone else's 😁

## How It Fits Together

Nythera is split into three related projects:

- [Nythera Shell](https://github.com/Nythera-Dev/Nythera-Shell) — The desktop shell.
- [NytheraLib](https://github.com/Nythera-Dev/NytheraLib) — Shared rendering, Wayland and UI infrastructure.
- **Nythera Files** — The standalone file manager.

Files links dynamically against the independently installed NytheraLib library.

The applications are developed together, but Files does not need the Shell to be running.

## What's Next?

There's still quite a bit on the to-do list.

The priority is making Files a reliable everyday application, not adding features simply for the sake of it.

## Building & Installation

Nythera Files is currently experimental and primarily developed on **Arch Linux with Umbriel**.

### Arch Linux (AUR)

Files and its shared library are available through the AUR.

```bash
# yay
yay -S nythera-files-git

# paru
paru -S nythera-files-git
```

NytheraLib is installed automatically as a dependency.

### Building from source

Nythera Files uses Meson and C++23 and requires a compatible installed version of NytheraLib.

Fresh local debug and ASan builds configured through `just` use Clang with libstdc++. Set both `CC` and `CXX` to select another compiler pair. Meson keeps the compiler recorded in an existing build directory, so switching compilers requires a fresh configure.

An Arch `PKGBUILD` is also provided in [`packaging/arch/`](packaging/arch/).

Other environments have not been extensively tested.

## Credits

Nythera Files grew out of Nythera Shell, itself a fork of [Noctalia](https://github.com/noctalia-dev/noctalia).

The underlying rendering and UI foundations owe a great deal to the original Noctalia developers and contributors. Recursive filename search adapts the GIO traversal and Unicode matching from [Luciole](https://github.com/noctalia-dev/luciole/tree/cb6375a5e046ae9ce3eaba7d12ba53a85e2c769a/src/fs) under the MIT licence.

Dolphin, Thunar, COSMIC Files and other Linux file managers have also provided plenty of inspiration.

Nythera Files is an independent project and is not affiliated with those applications or their developers.

## License

Nythera Files is licensed under the [MIT License](LICENSE).

---

I started this because I wanted a file manager that looked and behaved the way I imagined.

Somewhere along the way, that turned into building an entire application, a shared library and a small collection of repositories.

Apparently I have a problem with keeping projects small. 🤣
