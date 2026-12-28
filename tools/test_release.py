"""Exercise the release guards without building, networking or tagging a real repo."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import release


class ReleaseTest(unittest.TestCase):
    def test_guards(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)/'repo'
            root.mkdir()
            def run(*args):
                subprocess.run(['git',*args],cwd=root,check=True)
            run('init','-q')
            run('config','user.name','thevermin')
            run('config','user.email','341828814+thevermin@users.noreply.github.com')
            run('remote','add','origin','https://github.com/thevermin/VRmin.git')
            (root/'tools').mkdir()
            (root/'tools/release.py').write_bytes(Path(release.__file__).read_bytes())
            run('add','.')
            run('commit','--no-gpg-sign','-qm','fixture')
            with patch.object(release,'ROOT',root):
                commit = release.clean()
                (root/'new').touch()
                with self.assertRaises(SystemExit): release.clean()
                run('add','new')
                with self.assertRaises(SystemExit): release.clean()
                run('reset','-q','--','new')
                (root/'new').unlink()
                real = release.git
                def git(*args):
                    if args[0]=='ls-remote': return commit+'\trefs/heads/vrmin-os'
                    return real(*args)
                output = Path(tmp)/'out'
                def build(apk,archive,*unused):
                    apk.parent.mkdir(parents=True)
                    apk.touch()
                    archive.parent.mkdir(parents=True)
                    archive.touch()
                execute = subprocess.run
                def simulated(cmd,**kw):
                    if cmd[0] not in ('gradle','bash'): return execute(cmd,**kw)
                with patch.object(release,'git',git), patch('sys.argv',['release.py','v0.65','--build',str(output)]), \
                     patch.object(release,'versions',return_value=('1.67','167','0.65','65')), \
                     patch.object(release,'verify',side_effect=build), patch('subprocess.run',simulated), \
                     patch.object(Path,'is_file',return_value=True):
                    release.main()
                    self.assertEqual(real('rev-parse','v0.65^{commit}'),commit)
                    self.assertEqual(json.loads((output/'release.json').read_text())['commit'],commit)
                    with self.assertRaisesRegex(SystemExit,'etiqueta local'): release.main()


if __name__=='__main__':
    unittest.main()
