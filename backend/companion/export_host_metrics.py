"""Optional host-side dashboard publisher (Windows, macOS, Linux).
Run on the actual machine, not in the container, for host measurements.
Install psutil, then launch with --once or keep it open for periodic refresh.
"""
import argparse
import json
import os
import platform
import shutil
import socket
import subprocess
import time
from pathlib import Path
import psutil


def collect(disk):
    ram=psutil.virtual_memory(); fs=shutil.disk_usage(disk)
    cpu=psutil.cpu_percent(interval=0.5); used=int(100*fs.used/fs.total)
    cards=[{'label':'Host','value':socket.gethostname()[:48]},
           {'label':'CPU','value':f'{cpu:.0f} %','percent':int(cpu)},
           {'label':'RAM','value':f'{ram.used/2**30:.1f} / {ram.total/2**30:.1f} GB','percent':int(ram.percent)},
           {'label':'Disk','value':f'{fs.free/2**30:.1f} GB free','percent':used},
           {'label':'Uptime','value':f'{int((time.time()-psutil.boot_time())/3600)} h'}]
    try:
        exe=shutil.which('nvidia-smi')
        if exe:
            line=subprocess.check_output([exe,'--query-gpu=utilization.gpu,memory.used,memory.total','--format=csv,noheader,nounits'],text=True,timeout=3).splitlines()[0]
            usage,used,total=map(int,line.split(',')); cards.append({'label':'GPU / VRAM','value':f'{usage}% | {used}/{total} MB','percent':max(0,min(100,usage))})
    except (OSError,ValueError,IndexError,subprocess.SubprocessError): pass
    return {'updated_at':int(time.time()),'cards':cards}


def main():
    p=argparse.ArgumentParser(); p.add_argument('--output',type=Path,default=Path(__file__).parent/'config/dashboard.json');p.add_argument('--disk',default=str(Path.home().anchor));p.add_argument('--interval',type=int,default=15);p.add_argument('--once',action='store_true');args=p.parse_args()
    args.output.parent.mkdir(parents=True,exist_ok=True)
    try:
        while True:
            obj=collect(args.disk); tmp=args.output.with_suffix('.tmp');tmp.write_text(json.dumps(obj,ensure_ascii=False),encoding='utf-8');os.replace(tmp,args.output)
            if args.once:return
            time.sleep(max(5,args.interval))
    except KeyboardInterrupt:return

if __name__=='__main__':main()
