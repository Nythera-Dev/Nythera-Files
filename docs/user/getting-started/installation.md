# Installation and updates

## Arch Linux

The AUR currently lists [`nythera-files-git`](https://aur.archlinux.org/packages/nythera-files-git), which tracks the `testing` branch and depends on the compatible `nythera-lib-git` package. A stable `nythera-files` package is not currently listed. The package targets x86_64.

With an AUR helper, install the package and its dependencies:

```fish
yay -S nythera-files-git
paru -S nythera-files-git
```

Use the command for the AUR helper installed on your system. If you build directly from the AUR recipe, install a compatible `nythera-lib-git` package first, building it separately if needed. The `-s` option uses `pacman` to resolve dependencies and cannot fetch packages from the AUR.

```fish
git clone https://aur.archlinux.org/nythera-files-git.git
cd nythera-files-git
makepkg -si
```

The recipe builds Files from the `testing` branch, enables native archive support, and installs its desktop entry and privileged helpers. Read the [optional dependency list](../reference/optional-dependencies.md) before adding feature-specific packages.

## Updating

Update `nythera-files-git` with your usual AUR helper or rebuild the checked-out recipe with `makepkg -si`. Because this is a development package, updates may include behaviour changes. Keep NytheraLib updated with it; the package dependency enforces the minimum library version and SONAME.

## Other systems

Files is a Linux Wayland application. Arch Linux is the packaged and primary development target. The project also provides a [Meson build definition](https://github.com/Nythera-Dev/Nythera-Files), but source builds require a compatible installed NytheraLib and the development dependencies described by that checkout. Other distributions and compositors have not been broadly validated. See [known limitations](../reference/limitations.md).
