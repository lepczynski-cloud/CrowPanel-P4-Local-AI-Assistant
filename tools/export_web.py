#!/usr/bin/env python3
"""Export only a real ESP-IDF build, deriving flash offsets from flasher_args.json."""
import hashlib,json,pathlib,subprocess,sys,shutil,re
ROOT=pathlib.Path(__file__).resolve().parents[1]
NAME='Local Desk AI Pro - DHE04107D V1.1'; CHIP='ESP32-P4'; APP=0x10000; FLASH=16*1024*1024
HARDWARE='CrowPanel P4-Advance HMI Display 7.0 V1.1 (DHE04107D)'

def check_p4_v1_image(raw):
    assert len(raw) >= 24 and raw[0] == 0xe9 and int.from_bytes(raw[12:14], 'little') == 18, 'Invalid ESP32-P4 image'
    minimum = int.from_bytes(raw[15:17], 'little')
    maximum = int.from_bytes(raw[17:19], 'little')
    assert (minimum, maximum) == (0, 199), f'Wrong P4 silicon target: {minimum}..{maximum}; expected 0..199 for V1.1'


def export(build,out):
    build=pathlib.Path(build).resolve();out=pathlib.Path(out).resolve()
    v=(ROOT/'VERSION').read_text().strip();assert re.fullmatch(r'\d+\.\d+\.\d+',v)
    args=json.loads((build/'flasher_args.json').read_text())
    assert args['extra_esptool_args']['chip']=='esp32p4', 'Wrong target'
    parts=sorted((int(addr,0),build/file) for addr,file in args['flash_files'].items())
    assert any(a==0x2000 and p.name=='bootloader.bin' for a,p in parts), 'Wrong P4 bootloader offset'
    assert any(a==0x8000 and p.name=='partition-table.bin' for a,p in parts), 'Wrong partition table'
    assert any(a==APP and p.name=='local_desk_ai_pro.bin' for a,p in parts), 'Wrong app offset'
    assert all(p.is_file() and p.stat().st_size>0 for _,p in parts)
    for i,(a,p) in enumerate(parts):
        assert a+p.stat().st_size <= (parts[i+1][0] if i+1<len(parts) else FLASH), 'Overlapping flash parts'
        assert a not in range(0x9000,0xf000), 'Unexpected NVS write'
    app=next(p for a,p in parts if a==APP);assert app.stat().st_size<=0x700000
    # Verify app image header contains P4 chip ID (18), magic and ESP application magic.
    raw=app.read_bytes();check_p4_v1_image(raw)
    assert raw[32:36]==bytes.fromhex('3254cdab'), 'Invalid P4 app image'
    check_p4_v1_image(next(p for a,p in parts if a==0x2000).read_bytes())
    out.mkdir(parents=True,exist_ok=True)
    factory=out/'local-desk-ai-pro-v1.1.factory.bin';update=out/'local-desk-ai-pro-v1.1.update.bin'
    cmd=[sys.executable,'-m','esptool','--chip','esp32p4','merge_bin','-o',str(factory),'--flash_mode','keep','--flash_size','keep','--flash_freq','keep']
    for a,p in parts: cmd.extend([hex(a),str(p)])
    subprocess.run(cmd,check=True);shutil.copyfile(app,update)
    # Merged file must include exactly the generated app at the expected offset.
    merged=factory.read_bytes();assert len(merged)<=FLASH and merged[APP:APP+len(raw)]==raw
    def manifest(name,offset,erase):
        return {'name':NAME,'version':v,'new_install_prompt_erase':erase,'builds':[{'chipFamily':CHIP,'serialType':'uart','parts':[{'path':name,'offset':offset}]}]}
    for file,obj in [('manifest.json',manifest(factory.name,0,True)),('manifest-update.json',manifest(update.name,APP,False))]:
        (out/file).write_text(json.dumps(obj,indent=2)+'\n')
    files={p.name:{'bytes':p.stat().st_size,'sha256':hashlib.sha256(p.read_bytes()).hexdigest()} for p in (factory,update)}
    (out/'build-info.json').write_text(json.dumps({'name':NAME,'chip':CHIP,'hardware':HARDWARE,'sku':'DHE04107D','pcb_revision':'1.1','chip_revision_min':0,'chip_revision_max':199,'version':v,'release_version':v,'normal_update_preserves_settings':True,'files':files},indent=2)+'\n')
    (out/'SHA256SUMS.txt').write_text(''.join(f'{f["sha256"]}  {n}\n' for n,f in files.items()))
if __name__=='__main__':export(*sys.argv[1:])
