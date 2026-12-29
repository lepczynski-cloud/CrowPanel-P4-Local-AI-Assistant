#!/usr/bin/env python3
import json,pathlib,sys,zipfile
from export_web import check_p4_v1_image,check_partitions,HARDWARE,NAME,PARTS,FACTORY,RECOVERY,BOOT,TABLE,UPDATE,SCHEMA,digest,manifest,FLASH
p=pathlib.Path(sys.argv[1]);info=json.loads((p/'build-info.json').read_text());assert info['chip']=='ESP32-P4' and info['hardware']==HARDWARE and info['name']==NAME
assert info['installer_schema']==SCHEMA and info['sku']=='DHE04107D' and info['pcb_revision']=='1.1' and info['chip_revision_min']==0 and info['chip_revision_max']==199
assert info['version']==info['release_version'] and info['normal_update_preserves_settings'] is True
for name,factory in [('manifest.json',True),('manifest-update.json',False)]:assert json.loads((p/name).read_text())==manifest(info['version'],factory)
names=[name for name,_,_ in PARTS]+[FACTORY,RECOVERY]
assert set(info['files'])==set(names)
for name in names:assert digest((p/name).read_bytes())==info['files'][name],f'Invalid hash: {name}'
f=(p/FACTORY).read_bytes();assert len(f)<=FLASH and f[0x9000:0xf000]==b'\xff'*0x6000
for name,offset,limit in PARTS:
    raw=(p/name).read_bytes();assert 0<len(raw)<=limit and len(raw)%4==0
    # merge_bin can omit up to three alignment bytes at the end of the final image.
    end=min(len(f),offset+len(raw));assert end>offset and f[offset:end]==raw[:end-offset] and raw[end-offset:]==b'\xff'*(len(raw)-(end-offset))
check_p4_v1_image((p/BOOT).read_bytes());check_p4_v1_image((p/UPDATE).read_bytes());check_partitions((p/TABLE).read_bytes())
assert (p/UPDATE).read_bytes()[32:36]==bytes.fromhex('3254cdab')
sums=''.join(f'{info["files"][n]["sha256"]}  {n}\n' for n in names[:-1]);assert (p/'SHA256SUMS.txt').read_text()==sums
with zipfile.ZipFile(p/RECOVERY) as z:
    assert set(z.namelist())=={n for n,_,_ in PARTS}|{'SHA256SUMS.txt'} and z.testzip() is None
    for n,_,_ in PARTS:assert z.read(n)==(p/n).read_bytes()
    assert z.read('SHA256SUMS.txt').decode()==''.join(line for line in sums.splitlines(keepends=True) if not line.rstrip().endswith(FACTORY))
print('Verified V1.1 silicon headers, partition layout, individual flash images, manifests, recovery ZIP and hashes.')
