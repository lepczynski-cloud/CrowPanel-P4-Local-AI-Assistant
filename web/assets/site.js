'use strict';

const byId = id => document.getElementById(id);
const PREFIX = 'local-desk-ai-pro-v1.1.';
const BOOT = PREFIX + 'bootloader.bin';
const TABLE = PREFIX + 'partitions.bin';
const APP = PREFIX + 'update.bin';
const FACTORY = PREFIX + 'factory.bin';
const RECOVERY = PREFIX + 'recovery.zip';
const PARTS = [[BOOT,0x2000,0x6000],[TABLE,0x8000,0x1000],[APP,0x10000,0x700000]];
const options = {
  factory: {manifest:'manifest.json', parts:PARTS},
  update: {manifest:'manifest-update.json', parts:[PARTS[2]]}
};
let release = null, busy = false, reloadRequired = false;
const supported = () => window.isSecureContext && 'serial' in navigator && !!window.crypto?.subtle;
function state(id, ready, text) {
  const status=byId(id+'Status');
  status.textContent=text;status.classList.toggle('ready',ready);status.classList.toggle('missing',!ready);
  byId(id+'Actions').hidden=!ready;
}
function validFile(info,name,limit,aligned=false) {
  const f=info.files?.[name];
  return f && Number.isInteger(f.bytes) && f.bytes>0 && f.bytes<=limit && (!aligned || f.bytes%4===0) &&
    /^[0-9a-f]{64}$/.test(f.sha256) && /^[0-9a-f]{32}$/.test(f.md5);
}
function sameParts(actual,expected) {
  return Array.isArray(actual) && actual.length===expected.length && expected.every(([path,offset],i)=>actual[i]?.path===path&&actual[i]?.offset===offset);
}
function releasePath(name,version) {return './firmware/'+name+(version?'?v='+encodeURIComponent(version):'');}
async function request(path) {
  const response=await fetch(path,{cache:'no-store',signal:AbortSignal.timeout(60000)});
  if(!response.ok)throw new Error('HTTP '+response.status+' for '+path);
  return response;
}
async function getJson(name,version) {return (await request(releasePath(name,version))).json();}
function log(text) {
  const el=byId('flashLog');el.textContent=(el.textContent+text).slice(-60000);el.scrollTop=el.scrollHeight;
}
function status(text) {byId('browserStatus').textContent=text;}
function syncInstaller() {
  const confirmed=byId('revisionConfirm').checked;
  for(const id of Object.keys(options)){
    const button=byId(id+'Install');
    button.hidden=!supported();button.disabled=!release||!confirmed||busy||reloadRequired||(id==='update'&&!byId('updateConfirm').checked);
  }
  for(const id of ['revisionConfirm','updateConfirm','eraseConfirm'])byId(id).disabled=busy||reloadRequired;
  byId('manualMode').disabled=busy||reloadRequired;
}
async function checkRelease() {
  try {
    const info=await getJson('build-info.json');
    if(info.installer_schema!==2||info.name!=='Local Desk AI Pro - DHE04107D V1.1'||info.chip!=='ESP32-P4'||
      info.hardware!=='CrowPanel P4-Advance HMI Display 7.0 V1.1 (DHE04107D)'||info.sku!=='DHE04107D'||info.pcb_revision!=='1.1'||
      info.chip_revision_min!==0||info.chip_revision_max!==199||!/^\d+\.\d+\.\d+$/.test(info.release_version||'')||
      info.version!==info.release_version||info.normal_update_preserves_settings!==true||
      PARTS.some(([n,,limit])=>!validFile(info,n,limit,true))||!validFile(info,FACTORY,16777216)||!validFile(info,RECOVERY,16777216))throw new Error('Unexpected release metadata');
    for(const option of Object.values(options)){
      const m=await getJson(option.manifest,info.version);
      if(m.name!==info.name||m.version!==info.version||m.new_install_prompt_erase!==false||m.builds?.length!==1||
        m.builds[0].chipFamily!=='ESP32-P4'||!sameParts(m.builds[0].parts,option.parts))throw new Error('Invalid or mismatched installer manifest');
    }
    release=info;
    for(const [id,option] of Object.entries(options)){
      const bytes=option.parts.reduce((sum,[name])=>sum+info.files[name].bytes,0);
      state(id,true,'Firmware ready · '+(bytes/1048576).toFixed(2)+' MiB');
    }
    byId('releaseVersion').textContent='Firmware v'+info.release_version;byId('releaseVersion').classList.add('ready');
    byId('heroRelease').textContent='Firmware v'+info.release_version;byId('featureVersion').textContent='v'+info.release_version;
    byId('releaseLinks').hidden=false;
    for(const el of document.querySelectorAll('[data-firmware]'))el.href=releasePath(el.dataset.firmware,info.version);
    status(supported()?'Ready. Enter download mode and confirm the exact PCB before installing.':'Use desktop Chrome or Edge over HTTPS, or download the recovery files.');
  }catch(error){
    release=null;byId('releaseVersion').textContent='Firmware not available yet';byId('releaseVersion').classList.remove('ready');
    byId('heroRelease').textContent='Build unavailable';byId('featureVersion').textContent='not published';
    for(const id of Object.keys(options))state(id,false,'No verified firmware in this deployment.');
    byId('releaseLinks').hidden=true;status('Firmware unavailable: '+error.message+'. Reload after a successful build.');
  }finally{syncInstaller();}
}
const hex=bytes=>Array.from(bytes,b=>b.toString(16).padStart(2,'0')).join('');
function checkImage(data){
  const view=new DataView(data.buffer,data.byteOffset,data.byteLength);
  if(data.length<24||data[0]!==0xe9||view.getUint16(12,true)!==18||view.getUint16(15,true)!==0||view.getUint16(17,true)!==199)throw new Error('Invalid V1.1 image header');
}
async function fetchPart(info,[name,address]) {
  const file=info.files[name],res=await request(releasePath(name,info.version));
  // Refuse a corrupt or stale CDN response before opening the serial port.
  const data=new Uint8Array(await res.arrayBuffer());
  if(data.length!==file.bytes||hex(new Uint8Array(await crypto.subtle.digest('SHA-256',data)))!==file.sha256)throw new Error('SHA-256 mismatch: '+name);
  if(address===0x2000||address===0x10000)checkImage(data);
  if(address===0x8000&&(data[0]!==0xaa||data[1]!==0x50))throw new Error('Invalid partition table header');
  return {data,address,md5:file.md5,name};
}
// A timeout does not start another serial operation. Until the first promise settles
// the user must close the tab before retrying; no concurrent flash or reset.
class StageTimeout extends Error {}
function guarded(promise,ms,label){
  let t;
  return Promise.race([promise,new Promise((_,reject)=>{t=setTimeout(()=>reject(new StageTimeout(label+' timed out')),ms);})]).finally(()=>clearTimeout(t));
}
function writeWithWatchdog(loader,parts,erase){
  let timer,finished=false,index=0;
  return new Promise((resolve,reject)=>{
    const arm=()=>{clearTimeout(timer);timer=setTimeout(()=>{finished=true;reject(new StageTimeout('No response during write/verification'));},180000);};
    arm();
    Promise.resolve().then(()=>loader.writeFlash({
      fileArray:parts.map(({data,address})=>({data,address})),flashSize:'keep',flashMode:'keep',flashFreq:'keep',eraseAll:erase,compress:true,
      calculateMD5Hash(image){
        if(finished)throw new Error('Write session timed out; refusing to begin another image');
        const part=parts[index++];
        if(!part||image.length!==part.data.length||!image.every((b,i)=>b===part.data[i]))throw new Error('Unexpected transformation of flash image');
        return part.md5;
      },
      reportProgress(i,written,total){
        if(finished)return;
        arm();const p=parts[i];if(!p||total<=0)return;
        const percent=Math.min(100,Math.floor(written/total*100));
        byId('flashProgress').value=((i+percent/100)/parts.length)*100;
        status('Part '+(i+1)+'/'+parts.length+' at 0x'+p.address.toString(16)+': '+(written>=total?'data sent; waiting for MD5 verification…':percent+'% written'));
      }
    })).then(()=>{if(finished)return;finished=true;clearTimeout(timer);if(index!==parts.length)reject(new Error('Not all images were verified'));else resolve();},e=>{if(finished)return;finished=true;clearTimeout(timer);reject(e);});
  });
}
async function install(id){
  if(!release||!supported()||busy||reloadRequired||!byId('revisionConfirm').checked||(id==='update'&&!byId('updateConfirm').checked))return;
  const erase=id==='factory'&&byId('eraseConfirm').checked;
  if(erase&&!window.confirm('Erase all P4 flash, including settings and files? This is not necessary after a previous erase.'))return;
  const manual=byId('manualMode').checked;
  busy=true;syncInstaller();byId('flashLog').textContent='';byId('flashProgress').value=0;
  let transport=null,port=null,verified=false,stage='port selection';
  try{
    // requestPort must be called immediately from the click (user gesture).
    status('Choose the UART0 serial port.');port=await navigator.serial.requestPort();
    stage='firmware download';status('Downloading firmware and checking SHA-256…');
    const parts=await Promise.all(options[id].parts.map(p=>fetchPart(release,p)));
    stage='installer load';
    const {ESPLoader,Transport}=await guarded(import(new URL('./firmware/esptool-js-0.7.1.mjs',document.baseURI).href),30000,'Installer module load');
    const terminal={clean:()=>{},writeLine:s=>log(String(s)+'\n'),write:s=>log(String(s))};
    transport=new Transport(port,false);
    const loader=new ESPLoader({transport,baudrate:115200,romBaudrate:115200,serialOptions:{bufferSize:65536},terminal});
    stage='chip detection';status('Connecting to P4 ROM at 115200 baud…');
    await guarded(loader.detectChip(manual?'no_reset':'default_reset',5),60000,'Chip detection');
    if(loader.chip?.CHIP_NAME!=='ESP32-P4'||loader.secureDownloadMode)throw new Error('Expected an unlocked ESP32-P4, not '+(loader.chip?.CHIP_NAME||'unknown chip'));
    const revision=await guarded(loader.chip.getChipRevision(loader),15000,'Read silicon revision');
    if(!Number.isInteger(revision)||revision<0||revision>199)throw new Error('Incompatible silicon revision '+revision+'; V1.1 requires pre-3.0 silicon');
    log('Detected ESP32-P4 silicon v'+Math.floor(revision/100)+'.'+revision%100+' (PCB marking must be checked manually).\n');
    // esptool-js 0.7.1 treats numeric revision zero as false when selecting the stub.
    // Do not upload a potentially incorrect stub; the Python recovery tool handles this case.
    if(revision===0)throw new Error('P4 silicon v0.0: use the command-line recovery files (browser stub selection is ambiguous)');
    const sec=await guarded(loader.getSecurityInfo(),15000,'Read security flags');
    const cryptBits=Number(sec.flashCryptCnt).toString(2).split('1').length-1;
    if(!Number.isInteger(sec.flashCryptCnt)||cryptBits%2||await guarded(loader.chip.getSecureBootEnabled(loader),15000,'Read secure boot state'))throw new Error('Secure boot or flash encryption enabled; refusing unsigned firmware');
    stage='flasher startup';status('Starting revision-specific flasher stub…');
    await guarded(loader.chip.postConnect(loader),20000,'P4 post-connect');
    await guarded(loader.runStub(),30000,'Stub upload');
    if(!loader.IS_STUB)throw new Error('Flasher stub did not start');
    const size=await guarded(loader.detectFlashSize(),15000,'Flash size detection');
    if(size!=='16MB')throw new Error('Expected 16 MB flash, detected '+String(size));
    log('Flash size: '+size+'\n');
    if(id==='update'){
      stage='partition check';status('Checking existing partition layout…');
      const hash=await guarded(loader.flashMd5sum(0x8000,release.files[TABLE].bytes),20000,'Partition check');
      if(hash!==release.files[TABLE].md5)throw new Error('Existing partition table differs. Use Factory / Recovery first.');
    }
    stage='flash write and MD5 verification';status(erase?'Erasing and flashing P4…':'Writing P4 without full erase…');
    log('Full-chip erase: '+(erase?'explicitly enabled':'disabled')+'\n');
    await writeWithWatchdog(loader,parts,erase);
    verified=true;byId('flashProgress').value=100;
    log('All image writes and device MD5 comparisons completed. No automatic reboot requested.\n');
    status('Flash verified. Closing serial connection…');
  }catch(error){
    log('\nERROR ('+stage+'): '+String(error.message||error)+'\n');
    if(error instanceof StageTimeout){reloadRequired=true;status('Timeout during '+stage+'. Result unknown. If transfer has stopped, close this tab, re-enter BOOT mode, and retry or use command-line recovery.');}
    else if(error.name==='NotFoundError'&&stage==='port selection')status('No serial port selected.');
    else status('Installation failed during '+stage+': '+String(error.message||error)+'. See log.');
  }finally{
    // Never close/reopen the port while a timed-out operation may still own it.
    if(transport&&!reloadRequired){
      try{await guarded(transport.disconnect(),10000,'Serial close');}
      catch(error){reloadRequired=true;log('Serial close incomplete: '+String(error.message||error)+'\n');}
    }
    if(verified)status(reloadRequired?'Flash verified. Close this tab to release the port, then press RESET (do not hold BOOT).':'Flash verified successfully. Press RESET once (do not hold BOOT) or power-cycle the panel.');
    else if(reloadRequired&&!byId('browserStatus').textContent.startsWith('Timeout'))status(byId('browserStatus').textContent+' Close this tab before retrying.');
    busy=false;syncInstaller();
  }
}
for(const id of Object.keys(options))byId(id+'Install').addEventListener('click',()=>install(id));
for(const id of ['revisionConfirm','updateConfirm','eraseConfirm'])byId(id).addEventListener('change',syncInstaller);
byId('copyLog').addEventListener('click',async()=>{try{await navigator.clipboard.writeText(byId('flashLog').textContent);byId('copyLog').textContent='Copied';}catch{byId('copyLog').textContent='Select and copy the log';}});
syncInstaller();checkRelease();
