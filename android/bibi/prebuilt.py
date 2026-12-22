"""Fill a fresh checkout's *missing* submodule data from the matched public BiBi release.

Invoked by android/prepare.sh, without submodule checkout. Only unpack the known library,
OpenCC data and the targets of tracked shared file links. No data from the phone.
"""
from hashlib import file_digest
from pathlib import Path
import argparse
from zipfile import ZipFile


def prepare(root, apk):
    expected = Path(__file__).with_name('v3.sha256').read_text().split()[0]
    with apk.open('rb') as f:
        if file_digest(f, 'sha256').hexdigest() != expected:
            raise ValueError('Need BryceWG BiBi 3.3.12-v3 arm64 release, not 3.3.13')
    app = root.resolve() / 'app'
    shared = app / 'src/main/assets/shared'
    with ZipFile(apk) as z:
        dest = {app / 'prebuilt/arm64-v8a/librime_jni.so': 'lib/arm64-v8a/librime_jni.so'}
        for link in shared.iterdir():
            if link.is_symlink():
                path = link.resolve()
                if not path.is_relative_to(app / 'data/rime'):
                    raise ValueError('Unexpected asset link')
                dest[path] = 'assets/shared/' + link.name
        for name in z.namelist():
            if name.startswith('assets/shared/opencc/') and not name.endswith('/'):
                dest[shared / 'opencc' / Path(name).name] = name
        for path, name in dest.items():
            if path.exists() or path.is_symlink() or not path.resolve().is_relative_to(app):
                raise ValueError(f'Refusing to overwrite or write outside checkout: {path}')
            z.getinfo(name)
        for path, name in dest.items():
            path.parent.mkdir(exist_ok=True, parents=True)
            with path.open('xb') as f:
                f.write(z.read(name))
        print('Verified matching 3.3.12-v3, installed', len(dest), 'build inputs')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('checkout', type=Path)
    p.add_argument('release_apk', type=Path)
    args = p.parse_args()
    prepare(args.checkout, args.release_apk)
