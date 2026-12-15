# Installation and updates

## Arch Linux

The [`nythera-files-git` AUR package](https://aur.archlinux.org/packages/nythera-files-git) tracks the `testing` branch and targets x86_64. The modular Files recipe requires all fourteen NytheraLib modules at version `0.7.0` or newer with matching SONAMEs.

If you have the old `nythera-lib-git` aggregate installed, wait until the modular Lib and Files packages are both available. Close Files, uninstall the dependent applications and then remove the aggregate. Reinstall Files using your AUR helper. Rebuild any other local consumers against the modules.

With an AUR helper, install the package and its dependencies:

```fish
yay -S nythera-files-git
paru -S nythera-files-git
```

Use the command for the AUR helper installed on your system. If you build Files directly from its AUR recipe, install the compatible NytheraLib module packages first with an AUR helper. `makepkg -s` uses `pacman` to resolve repository dependencies and cannot fetch AUR packages.

```fish
git clone https://aur.archlinux.org/nythera-files-git.git
cd nythera-files-git
makepkg -si
```

The recipe builds Files from the `testing` branch, enables native archive support, and installs its desktop entry and privileged helpers. Read the [optional dependency list](../reference/optional-dependencies.md) before adding feature-specific packages.

## Updating

Update `nythera-files-git` with your usual AUR helper or rebuild the checked-out recipe with `makepkg -si`. Because this is a development package, updates may include behaviour changes. Keep the NytheraLib modules updated with it. Package dependencies enforce their minimum versions and SONAMEs.

## Other systems

Files is a Linux Wayland application. Arch Linux is the packaged and primary development target. The project also provides a [Meson build definition](https://github.com/Nythera-Dev/Nythera-Files), but source builds require a compatible installed NytheraLib and the development dependencies described by that checkout. Other distributions and compositors have not been broadly validated. See [known limitations](../reference/limitations.md).
