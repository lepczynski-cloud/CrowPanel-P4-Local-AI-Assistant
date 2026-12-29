"""Synthetic layout exercise only: never publish these fixtures as firmware."""
import importlib.util, pathlib, tempfile, json, subprocess, sys
from unittest.mock import patch
root=pathlib.Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('export',root/'tools/export_web.py'); m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
with tempfile.TemporaryDirectory() as tmp:
    build=pathlib.Path(tmp)/'build';build.mkdir();out=pathlib.Path(tmp)/'out'
    app=bytearray(4096);app[0]=0xe9;app[12:14]=(18).to_bytes(2,'little');app[32:36]=bytes.fromhex('3254cdab')
    blobs={'0x2000':('bootloader.bin',b'B'*4096),'0x8000':('partition-table.bin',b'P'*4096),'0x10000':('local_desk_ai_pro.bin',app)}
    for name,data in blobs.values():(build/name).write_bytes(data)
    args={'extra_esptool_args':{'chip':'esp32p4'},'flash_files':{addr:name for addr,(name,_) in blobs.items()}}
    (build/'flasher_args.json').write_text(json.dumps(args))
    def fake_merge(cmd,check):
        merged=bytearray(b'\xff'*(0x10000+len(app)))
        for addr,(_,data) in blobs.items():
            at=int(addr,0);merged[at:at+len(data)]=data
        pathlib.Path(cmd[cmd.index('-o')+1]).write_bytes(merged)
    with patch.object(m.subprocess,'run',fake_merge):m.export(build,out)
    subprocess.run([sys.executable,str(root/'tools/verify_release.py'),str(out)],check=True)
    args['extra_esptool_args']['chip']='esp32s3';(build/'flasher_args.json').write_text(json.dumps(args))
    try:m.export(build,out)
    except AssertionError:pass
    else:raise AssertionError('Wrong chip accepted')
print('Synthetic export and wrong-chip rejection passed')
