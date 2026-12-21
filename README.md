# packages

A small package manager for Windows, macOS, and Linux that supports user and system installs.

## Build

Requires a C23-capable compiler and `curl` + `zip`/`unzip` (or `bsdtar`) available at runtime.

```sh
make
```

Build the standalone package builder:

```sh
make pkgbuild
```

## Usage

```sh
./packages list
./packages list-installed
./packages list-system
./packages list-all
./packages install <package_name>
./packages install-system <package_name>
./packages remove <package_name>
./packages remove-system <package_name>
./packages autoremove [--system]
./packages setup
./packages setup --system
./packages --root /mnt/target setup --system
./packages --root /mnt/target install-system <package_name>
```

`--root <path>` is only supported for system commands (`install-system`, `remove-system`, `list-system`, `setup --system`, `autoremove --system`) and installs into that root using the normal system layout.

Set the package index base URL with `PACKAGES_SERVER` (defaults to `http://localhost:8000`).
The index is expected at `$PACKAGES_SERVER/packages.json`.

## pkgbuild

Create a self-contained `.package` from a directory (generates `info.json` and embedded `index.json` if missing):

```sh
./pkgbuild dir ./payload --name mypkg --desc "My package" --dep base --out-dir dist
```

Add a built package to a repo index (reads the package's embedded `index.json`):

```sh
./pkgbuild add-index dist/packages.json dist/mypkg.package
```

Convert local Debian packages:

```sh
./pkgbuild deb --out-dir dist --index dist/packages.json ./foo.deb ./bar.deb
```

Download and convert from APT (also pulls dependencies):

```sh
./pkgbuild apt --list packages --out-dir test --index test/packages.json
./pkgbuild apt curl jq
```

## Package format

`.package` archives are zip files. `info.json` drives install links and optional setup hooks; `index.json` carries repo metadata so the archive is self-contained.

```json
{
  "name": "mypkg",
  "deps": ["base"],
  "description": "My package"
}
```

`info.json`:

```json
{
  "bin": [{"name": "tool", "target": "usr/bin/tool"}],
  "lib": [],
  "setup_user": "scripts/setup-user.sh",
  "setup_system": "scripts/setup-system.sh"
}
```
