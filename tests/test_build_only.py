import json, tempfile, pathlib, sys, unittest, importlib.util
ROOT = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('build_only_idf',ROOT/'tools/build_only_idf.py')
mod = importlib.util.module_from_spec(spec);spec.loader.exec_module(mod)
class BuildOnly(unittest.TestCase):
    def test_skip_only_debuggers_and_preserve_metadata(self):
        data={'tools':[{'name':name,'install':'always','versions':[{'name':'original'}]} for name in ['openocd-esp32','riscv32-esp-elf-gdb','riscv32-esp-elf','esp-rom-elfs','cmake','ninja']]}
        data['tools'][0]['platform_overrides']=[{'platforms':['linux-i686'],'install':'on_request'}]
        with tempfile.TemporaryDirectory() as d:
            p=pathlib.Path(d)/'tools.json';p.write_text(json.dumps(data));mod.configure(p)
            result=json.loads(p.read_text());self.assertEqual(result['tools'][2:],data['tools'][2:]);self.assertEqual(result['tools'][0]['platform_overrides'][0]['install'],'never')
            self.assertEqual([x['install'] for x in result['tools'][:2]],['never','never']);self.assertEqual(result['tools'][0]['versions'],data['tools'][0]['versions'])
            mod.configure(p);self.assertEqual(json.loads(p.read_text()),result)
            p.write_text('{"tools":[]}');self.assertRaises(ValueError,mod.configure,p)
if __name__=='__main__':unittest.main()
