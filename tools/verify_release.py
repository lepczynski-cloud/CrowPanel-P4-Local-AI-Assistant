#!/usr/bin/env python3
import hashlib,json,pathlib,sys
p=pathlib.Path(sys.argv[1]);info=json.loads((p/'build-info.json').read_text());assert info['chip']=='ESP32-P4' and info['hardware']=='CrowPanel Advanced 7 P4 V2.0'
for manifest,name,offset in [('manifest.json','local-desk-ai-pro.factory.bin',0),('manifest-update.json','local-desk-ai-pro.update.bin',0x10000)]:
    m=json.loads((p/manifest).read_text());assert m['name']==info['name'] and m['version']==info['version'];assert m['builds']==[{'chipFamily':'ESP32-P4','serialType':'uart','parts':[{'path':name,'offset':offset}]}]
    assert m['new_install_prompt_erase']==(offset==0)
    b=(p/name).read_bytes();assert len(b)==info['files'][name]['bytes'];assert hashlib.sha256(b).hexdigest()==info['files'][name]['sha256']
f=(p/'local-desk-ai-pro.factory.bin').read_bytes();u=(p/'local-desk-ai-pro.update.bin').read_bytes();assert f[0x10000:0x10000+len(u)]==u and f[0x9000:0xf000]==b'\xff'*0x6000
print('P4 manifests, NVS range, binary offsets and checksums verified')
