"""Exercise theme creation/selection in a temporary project, never the real default."""
from pathlib import Path
import json,os,shutil,subprocess,sys,tempfile,unittest
BASE=Path(__file__).resolve().parents[1]
class ThemeTools(unittest.TestCase):
    def test_scaffold_select_and_reject(self):
        with tempfile.TemporaryDirectory(prefix='g32_theme_tools_') as directory:
            root=Path(directory);app=root/'source/app/usb_display'
            shutil.copytree(BASE/'source/app/usb_display/ui',app/'ui',ignore=shutil.ignore_patterns('__pycache__'))
            shutil.copy2(BASE/'source/app/usb_display/theme_config.json',app/'theme_config.json')
            (root/'tools').mkdir();shutil.copy2(BASE/'tools/theme.py',root/'tools/theme.py')
            def command(*args,success=True):
                r=subprocess.run([sys.executable,str(root/'tools/theme.py'),*args],capture_output=True,text=True,env={**os.environ,'PYTHONDONTWRITEBYTECODE':'1'})
                self.assertEqual(r.returncode==0,success,r.stdout+r.stderr);return r.stdout
            original=(app/'theme_config.json').read_bytes()
            self.assertIn('endfield',command('--list'));command('--new','sample_theme')
            self.assertEqual((app/'theme_config.json').read_bytes(),original)
            data=json.loads((app/'ui/themes/sample_theme/theme.json').read_text());self.assertEqual(data['widgets'],[]);self.assertEqual(data['id'],'sample_theme')
            command('--select','sample_theme');self.assertEqual(json.loads((app/'theme_config.json').read_text())['theme'],'sample_theme')
            selected=(app/'theme_config.json').read_bytes()
            for args in [('--new','sample_theme'),('--new','../bad'),('--select','missing'),('--select','endfield;template')]:command(*args,success=False)
            self.assertEqual((app/'theme_config.json').read_bytes(),selected)
            command('--new','derived','--from','endfield');data=json.loads((app/'ui/themes/derived/theme.json').read_text());self.assertEqual(data['widgets'],['glass','nixie'])
if __name__=='__main__':unittest.main()
