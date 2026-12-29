#!/usr/bin/env python3
"""Export a real ESP-IDF build and verified per-address recovery images."""
import hashlib,json,pathlib,subprocess,sys,re,zipfile,struct
ROOT=pathlib.Path(__file__).resolve().parents[1]
NAME='Local Desk AI Pro - DHE04107D V1.1'; CHIP='ESP32-P4'; APP=0x10000; FLASH=16*1024*1024
HARDWARE='CrowPanel P4-Advance HMI Display 7.0 V1.1 (DHE04107D)'
BOOT='local-desk-ai-pro-v1.1.bootloader.bin'
TABLE='local-desk-ai-pro-v1.1.partitions.bin'
UPDATE='local-desk-ai-pro-v1.1.update.bin'
FACTORY='local-desk-ai-pro-v1.1.factory.bin'
RECOVERY='local-desk-ai-pro-v1.1.recovery.zip'
PARTS=[(BOOT,0x2000,0x6000),(TABLE,0x8000,0x1000),(UPDATE,APP,0x700000)]
SCHEMA=2

def check_p4_v1_image(raw):
    assert len(raw) >= 24 and raw[0] == 0xe9 and int.from_bytes(raw[12:14], 'little') == 18, 'Invalid ESP32-P4 image'
    minimum = int.from_bytes(raw[15:17], 'little')
    maximum = int.from_bytes(raw[17:19], 'little')
    assert (minimum, maximum) == (0, 199), f'Wrong P4 silicon target: {minimum}..{maximum}; expected 0..199 for V1.1'

def check_partitions(raw):
    expected=[(1,2,0x9000,0x6000,b'nvs'),(1,1,0xf000,0x1000,b'phy_init'),(0,0,APP,0x700000,b'factory'),(1,0x82,0x710000,0x8f0000,b'storage')]
    actual=[]
    for pos in range(0,len(raw)-31,32):
        entry=raw[pos:pos+32]
        if entry[:2]==b'\xff\xff':break
        if entry[:2]==b'\xeb\xeb':
            assert entry[16:]==hashlib.md5(raw[:pos]).digest(), 'Partition table MD5 mismatch'
            break
        magic,typ,sub,addr,size,label,flags=struct.unpack('<HBBII16sI',entry)
        assert magic==0x50aa and flags==0, 'Invalid partition table entry'
        actual.append((typ,sub,addr,size,label.split(b'\0')[0]))
    assert actual==expected, 'Unexpected partition layout; refusing to publish'

def manifest(version, factory):
    parts=PARTS if factory else PARTS[-1:]
    return {'name':NAME,'version':version,'new_install_prompt_erase':False,'builds':[{'chipFamily':CHIP,'parts':[{'path':name,'offset':offset} for name,offset,_ in parts]}]}

def digest(raw):return {'bytes':len(raw),'sha256':hashlib.sha256(raw).hexdigest(),'md5':hashlib.md5(raw).hexdigest()}

def export(build,out):
    build=pathlib.Path(build).resolve();out=pathlib.Path(out).resolve()
    v=(ROOT/'VERSION').read_text().strip();assert re.fullmatch(r'\d+\.\d+\.\d+',v)
    args=json.loads((build/'flasher_args.json').read_text())
    assert args['extra_esptool_args']['chip']=='esp32p4', 'Wrong target'
    parts=sorted((int(addr,0),build/file) for addr,file in args['flash_files'].items())
    assert [(a,p.name) for a,p in parts]==[(0x2000,'bootloader.bin'),(0x8000,'partition-table.bin'),(APP,'local_desk_ai_pro.bin')], 'Unexpected flash files or offsets'
    data=[p.read_bytes() for _,p in parts]
    for raw,(_,_,limit) in zip(data,PARTS):assert 0<len(raw)<=limit, 'Invalid part size'
    check_p4_v1_image(data[0]);check_p4_v1_image(data[2]);check_partitions(data[1])
    assert data[2][32:36]==bytes.fromhex('3254cdab'), 'Invalid P4 app image'
    out.mkdir(parents=True,exist_ok=True)
    factory=out/FACTORY
    # Preserve the SDK-generated header parameters; never guess/force chip settings.
    cmd=[sys.executable,'-m','esptool','--chip','esp32p4','merge_bin','-o',str(factory),'--flash_mode','keep','--flash_size','keep','--flash_freq','keep']
    for a,p in parts:cmd.extend([hex(a),str(p)])
    subprocess.run(cmd,check=True)
    merged=factory.read_bytes();assert len(merged)<=FLASH
    # Browser writes the three actual images (no padded NVS gap). Align to four bytes
    # so the flasher's own alignment does not change the expected MD5.
    for raw,(name,offset,limit) in zip(data,PARTS):
        assert merged[offset:offset+len(raw)]==raw, f'Merged image mismatch: {name}'
        aligned=raw+b'\xff'*(-len(raw)%4)
        assert len(aligned)<=limit
        (out/name).write_bytes(aligned)
    assert merged[0x9000:0xf000]==b'\xff'*0x6000
    for name,is_factory in [('manifest.json',True),('manifest-update.json',False)]:
        (out/name).write_text(json.dumps(manifest(v,is_factory),indent=2)+'\n')
    names=[p[0] for p in PARTS]+[FACTORY]
    sums=''.join(f'{digest((out/n).read_bytes())["sha256"]}  {n}\n' for n in names)
    (out/'SHA256SUMS.txt').write_text(sums)
    with zipfile.ZipFile(out/RECOVERY,'w',compression=zipfile.ZIP_DEFLATED) as z:
        for name,_,_ in PARTS:z.write(out/name,name)
        z.writestr('SHA256SUMS.txt',''.join(line for line in sums.splitlines(keepends=True) if not line.rstrip().endswith(FACTORY)))
    files={n:digest((out/n).read_bytes()) for n in names+[RECOVERY]}
    info={'installer_schema':SCHEMA,'name':NAME,'chip':CHIP,'hardware':HARDWARE,'sku':'DHE04107D','pcb_revision':'1.1','chip_revision_min':0,'chip_revision_max':199,'version':v,'release_version':v,'normal_update_preserves_settings':True,'files':files}
    (out/'build-info.json').write_text(json.dumps(info,indent=2)+'\n')
if __name__=='__main__':export(*sys.argv[1:])
