#!/usr/bin/env python3
import hashlib,json,pathlib,sys
from export_web import check_p4_v1_image, HARDWARE, NAME
p=pathlib.Path(sys.argv[1]);info=json.loads((p/'build-info.json').read_text());assert info['chip']=='ESP32-P4' and info['hardware']==HARDWARE and info['name']==NAME
assert info['sku']=='DHE04107D' and info['pcb_revision']=='1.1' and info['chip_revision_min']==0 and info['chip_revision_max']==199
for manifest,name,offset in [('manifest.json','local-desk-ai-pro-v1.1.factory.bin',0),('manifest-update.json','local-desk-ai-pro-v1.1.update.bin',0x10000)]:
    m=json.loads((p/manifest).read_text());assert m['name']==info['name'] and m['version']==info['version'];assert m['builds']==[{'chipFamily':'ESP32-P4','serialType':'uart','parts':[{'path':name,'offset':offset}]}]
    assert m['new_install_prompt_erase']==(offset==0)
    b=(p/name).read_bytes();assert len(b)==info['files'][name]['bytes'];assert hashlib.sha256(b).hexdigest()==info['files'][name]['sha256']
f=(p/'local-desk-ai-pro-v1.1.factory.bin').read_bytes();u=(p/'local-desk-ai-pro-v1.1.update.bin').read_bytes();assert f[0x10000:0x10000+len(u)]==u and f[0x9000:0xf000]==b'\xff'*0x6000
check_p4_v1_image(u)
check_p4_v1_image(f[0x2000:])
print('DHE04107D V1.1 manifests, silicon revision, NVS range, binary offsets and checksums verified')
