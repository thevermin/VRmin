"""Share Steam's Alyx saves with the native runtime, preserving existing data."""
import argparse
import ctypes
import errno
import filecmp
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile


def _present(path):
    return path.exists() or path.is_symlink()


def _directory(path):
    if _present(path) and not path.is_dir():
        raise RuntimeError('Save folder is missing, invalid, or a broken link: ' + str(path))


def _same(left, right):
    return left.exists() and right.exists() and os.path.samefile(left, right)


def _archive(path, backup_root):
    backup_root.mkdir(parents=True, exist_ok=True)
    container = Path(tempfile.mkdtemp(prefix='save-', dir=backup_root))
    destination = container / path.name
    if path.is_symlink():
        destination.symlink_to(path.resolve(strict=True), target_is_directory=True)
        path.unlink()
    else:
        try:
            path.rename(destination)
        except OSError as error:
            if error.errno != errno.EXDEV:
                raise
            shutil.move(str(path), str(destination))
    return destination


def _conflicts(source, destination):
    """Keep a slot intact when its two versions have diverged."""
    if not _present(destination):
        return False
    if source.is_symlink() or destination.is_symlink():
        return not _same(source, destination)
    if source.is_dir() and destination.is_dir():
        return any(_conflicts(item, destination / item.name) for item in source.iterdir())
    if source.is_file() and destination.is_file():
        return not filecmp.cmp(source, destination, shallow=False)
    return True


def _publish_missing(temporary, destination):
    """Publish a complete file atomically, including against a concurrent Cloud write."""
    if sys.platform == 'darwin':
        libc = ctypes.CDLL(None, use_errno=True)
        rename = libc.renamex_np
        rename.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint]
        rename.restype = ctypes.c_int
        # RENAME_EXCL from Darwin's stdio.h works on non-hardlink filesystems too.
        if rename(os.fsencode(temporary), os.fsencode(destination), 0x00000004) == 0:
            return
        error = ctypes.get_errno()
        if error != errno.EEXIST:
            raise OSError(error, os.strerror(error), str(destination))
    else:
        try:
            os.link(temporary, destination)
        except FileExistsError:
            pass


def _merge_missing(source, destination):
    """Copy complete missing entries; never overwrite either version of a save."""
    destination.mkdir(parents=True, exist_ok=True)
    for item in source.iterdir():
        target = destination / item.name
        if _same(item, target):
            continue
        if item.is_symlink():
            raise RuntimeError('Unexpected link inside the save folder: ' + str(item))
        if item.is_dir():
            if _present(target) and not target.is_dir():
                continue
            if re.fullmatch(r's-?\d+', item.name, re.IGNORECASE) and _conflicts(item, target):
                continue
            _merge_missing(item, target)
        elif item.is_file() and not _present(target):
            fd, temporary = tempfile.mkstemp(prefix='.save-import-', dir=destination)
            os.close(fd)
            temporary = Path(temporary)
            try:
                shutil.copy2(item, temporary)
                _publish_missing(temporary, target)
            finally:
                temporary.unlink(missing_ok=True)


def _lowercase(path):
    destination = path.with_name(path.name.lower())
    temporary = path.with_name('.case-normalize-' + path.name + '-' + str(os.getpid()))
    if _present(temporary):
        raise RuntimeError('Unfinished save-name normalization: ' + str(temporary))
    path.rename(temporary)
    try:
        temporary.rename(destination)
    except BaseException:
        temporary.rename(path)
        raise
    return destination


def normalize(root, backup_root=None):
    root = Path(root)
    _directory(root)
    if not root.is_dir():
        return []
    backup_root = Path(backup_root) if backup_root else root.parent / 'save-name-backups'
    changed = []
    for source in sorted(root.iterdir(), key=lambda p: p.name):
        if not source.is_dir() or not re.fullmatch(r'S-?\d+', source.name):
            continue
        destination = source.with_name(source.name.lower())
        if _present(destination) and not _same(source, destination):
            if not _conflicts(source, destination):
                _merge_missing(source, destination)
            _archive(source, backup_root)
        else:
            _lowercase(source)
        changed.append((source.name, destination.name))
    return changed


def native_steam_root():
    root = Path.home() / 'Library/Application Support/Steam'
    return root if root.is_dir() else None


def _vdf_value(text, key):
    match = re.search(r'"' + re.escape(key) + r'"\s*"((?:\\.|[^"\\])*)"', text)
    return match.group(1).replace('\\\\', '\\').replace('\\"', '"') if match else None


def steam_save_folders(steam_root):
    """Find Auto-Cloud's GameInstall paths without editing Steam's metadata."""
    steam_root = Path(steam_root)
    libraries = [steam_root]
    index = steam_root / 'steamapps/libraryfolders.vdf'
    if index.is_file():
        for value in re.findall(r'"path"\s*"((?:\\.|[^"\\])*)"', index.read_text(errors='replace')):
            library = Path(value.replace('\\\\', '\\').replace('\\"', '"'))
            if library.is_absolute() and library not in libraries:
                libraries.append(library)
    folders = []
    for library in libraries:
        manifest = library / 'steamapps/appmanifest_546560.acf'
        if not manifest.is_file():
            continue
        text = manifest.read_text(errors='replace')
        name = _vdf_value(text, 'installdir')
        if _vdf_value(text, 'appid') != '546560' or not name or Path(name).name != name or name in ('.', '..'):
            continue
        folders.append(library / 'steamapps/common' / name / 'game/hlvr/save')
    # Steam's real IPC-tracked native launches can use this fallback even when
    # content was downloaded outside Steam or is on an unregistered drive.
    folders.append(steam_root / 'steamapps/common/Half-Life Alyx/game/hlvr/save')
    return list(dict.fromkeys(folders))


def _share_alias(alias, canonical, backups):
    _directory(alias)
    if _same(alias, canonical):
        return
    if _present(alias):
        normalize(alias, backups)
        _merge_missing(alias, canonical)
        _archive(alias, backups)
    alias.parent.mkdir(parents=True, exist_ok=True)
    alias.symlink_to(canonical.resolve(strict=True), target_is_directory=True)


def prepare_saves(game_root, runtime_root, steam_root=None):
    """Use the ordinary Steam save folder for both Windows and native Alyx."""
    game_root, runtime_root = Path(game_root), Path(runtime_root)
    content = game_root / 'game/hlvr'
    native_parent = runtime_root / 'native-game/game/hlvr'
    if not content.is_dir() or not native_parent.is_dir():
        raise RuntimeError('The Alyx content or native runtime folder is missing.')
    canonical = content / 'save'
    native = native_parent / 'save'
    backups = game_root / 'verantyx-save-backups'
    variants = [p for p in content.iterdir() if p.name.lower() == 'save']
    for path in variants + [native]:
        _directory(path)
        if path.is_symlink():
            path.resolve(strict=True)
    if not _present(canonical) and variants:
        canonical = _lowercase(variants[0])
    elif len(variants) == 1 and variants[0].name != 'save':
        canonical = _lowercase(variants[0])
    if canonical.is_symlink() and native.is_dir() and not native.is_symlink() and _same(canonical, native):
        canonical.unlink()
        try:
            native.rename(canonical)
        except BaseException:
            canonical.symlink_to(native, target_is_directory=True)
            raise
    if not _present(canonical) and native.is_dir() and not native.is_symlink():
        native.rename(canonical)
    canonical.mkdir(exist_ok=True)
    normalize(canonical, backups)
    for source in variants:
        if not _present(source) or _same(source, canonical):
            continue
        normalize(source, backups)
        _merge_missing(source, canonical)
        _archive(source, backups)
    if _present(native) and not _same(native, canonical):
        normalize(native, backups)
        _merge_missing(native, canonical)
        _archive(native, backups)
    if not _present(native):
        native.symlink_to(canonical.resolve(strict=True), target_is_directory=True)
    elif not native.is_symlink():
        raise RuntimeError('The native save folder could not be linked safely.')
    normalize(canonical, backups)
    if steam_root is not None:
        for alias in steam_save_folders(steam_root):
            _share_alias(alias, canonical, backups)
    return canonical


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folders', nargs='*')
    parser.add_argument('--game-root', type=Path)
    parser.add_argument('--runtime-root', type=Path)
    args = parser.parse_args()
    if args.game_root or args.runtime_root:
        if not args.game_root or not args.runtime_root or args.folders:
            parser.error('Supply both --game-root and --runtime-root.')
        prepare_saves(args.game_root, args.runtime_root, native_steam_root())
        return
    # Existing installations gain migration when the app refreshes this helper.
    runtime = Path(__file__).resolve().parent
    for folder in args.folders:
        supplied = Path(folder)
        actual = supplied.parent.resolve() / supplied.name
        expected = (runtime / 'native-game/game/hlvr').resolve() / 'save'
        if actual == expected:
            prepare_saves(runtime.parent, runtime, native_steam_root())
        else:
            normalize(folder)


if __name__ == '__main__':
    main()
