"""Hector companion: read-only local library, pictures, dashboard and clock.
Run behind a trusted LAN firewall. No access to LocalAI or external URLs required.
"""
import hashlib
import hmac
import io
import json
import os
import re
import subprocess
import time
import threading
import unicodedata
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlsplit, parse_qs
from PIL import Image, ImageOps

ROOTS = {k: Path(os.environ.get(k.upper()+'_DIR', '/data/'+k)).resolve() for k in ('music','pictures')}
TOKEN = os.environ.get('HECTOR_TOKEN', '')
DASHBOARD = Path(os.environ.get('DASHBOARD_FILE', '/config/dashboard.json'))
MUSIC_EXT = {'.mp3','.flac','.wav','.ogg','.opus','.m4a','.aac','.wma'}
IMAGE_EXT = {'.jpg','.jpeg','.png','.webp','.bmp'}
MAX_ITEMS = 5000
PAGE = 32
WIDTH, HEIGHT = 588, 294
Image.MAX_IMAGE_PIXELS = 20_000_000
STREAMS = threading.BoundedSemaphore(2)

def folded(text):
    text = text.casefold().replace("ł", "l")
    return "".join(c for c in unicodedata.normalize("NFKD", text) if not unicodedata.combining(c))


def contained(root, path):
    try:
        p = path.resolve(strict=True)
        return p if p.is_file() and p.is_relative_to(root) else None
    except (OSError, RuntimeError):
        return None


def inventory(kind):
    root = ROOTS['pictures' if kind == 'pictures' else 'music']
    extensions = IMAGE_EXT if kind == 'pictures' else {'.m3u','.m3u8'} if kind == 'playlists' else MUSIC_EXT
    found = {}
    if not root.is_dir():
        return found
    for folder, dirs, names in os.walk(root, followlinks=False):
        dirs[:] = sorted(d for d in dirs if not d.startswith('.'))
        for name in sorted(names):
            if name.startswith('.') or Path(name).suffix.lower() not in extensions:
                continue
            p = contained(root, Path(folder)/name)
            if p is None: continue
            rel = p.relative_to(root).as_posix()
            key = hashlib.sha256(rel.encode()).hexdigest()[:24]
            found[key] = (rel, p)
            if len(found) >= MAX_ITEMS: return found
    return found


def entries(kind, query='', offset=0):
    items = inventory(kind)
    terms = folded(query).split()
    result = [{'id':k,'title':v[1].stem[:90], 'path':v[0][:240]} for k,v in items.items() if all(t in folded(v[0]) for t in terms)]
    result.sort(key=lambda i:i['path'].casefold())
    return {'items':result[offset:offset+PAGE], 'total':len(result), 'offset':offset}


def playlist(key):
    pair = inventory('playlists').get(key)
    if not pair: return []
    p = pair[1]
    if p.stat().st_size > 256*1024: return []
    root = ROOTS['music']; tracks = {v[1]:k for k,v in inventory('music').items()}
    result=[]
    for line in p.read_text(encoding='utf-8-sig',errors='replace').splitlines():
        line=line.strip().replace('\\','/')
        if not line or line.startswith('#') or '://' in line or Path(line).is_absolute() or re.match(r'^[A-Za-z]:',line): continue
        candidate = contained(root, p.parent/line)
        if candidate in tracks:
            result.append({'id':tracks[candidate],'title':candidate.stem[:90]})
        if len(result)>=PAGE: break
    return result


def picture(p):
    with Image.open(p) as image:
        image = ImageOps.exif_transpose(image).convert('RGB')
        image.thumbnail((WIDTH,HEIGHT),Image.Resampling.LANCZOS)
        canvas = Image.new('RGB',(WIDTH,HEIGHT),(8,16,30))
        canvas.paste(image,((WIDTH-image.width)//2,(HEIGHT-image.height)//2))
        pixels=bytearray(WIDTH*HEIGHT*2)
        for i,(r,g,b) in enumerate(canvas.getdata()):
            n=((r>>3)<<11)|((g>>2)<<5)|(b>>3)
            pixels[2*i]=n&255; pixels[2*i+1]=n>>8
        return pixels


def dashboard():
    # Explicit read-only JSON contract. No arbitrary URL or execution.
    if not DASHBOARD.is_file(): return {'cards':[]}
    if DASHBOARD.stat().st_size > 32768: raise ValueError('dashboard too large')
    data=json.loads(DASHBOARD.read_text(encoding='utf-8'))
    cards=[]
    for c in data.get('cards',[])[:6]:
        if not isinstance(c,dict): continue
        item={'label':str(c.get('label',''))[:40], 'value':str(c.get('value',''))[:48]}
        p=c.get('percent')
        if isinstance(p,(int,float)) and 0<=p<=100: item['percent']=int(p)
        cards.append(item)
    stamp=data.get('updated_at')
    return {'cards':cards,'updated_at':stamp if isinstance(stamp,(int,float)) and 0<stamp<4102444800 else None}


class Handler(BaseHTTPRequestHandler):
    protocol_version='HTTP/1.1'
    def log_message(self, fmt, *args):
        # Do not log paths, search terms or credentials.
        pass
    def reply(self, body, content_type='application/json', code=200):
        if not isinstance(body,(bytes,bytearray)):
            body=json.dumps(body,ensure_ascii=False,allow_nan=False).encode()
        self.send_response(code); self.send_header('Content-Type',content_type)
        self.send_header('Content-Length',str(len(body))); self.send_header('Cache-Control','no-store'); self.end_headers(); self.wfile.write(body)
    def do_GET(self):
        self.connection.settimeout(10)
        if not TOKEN or not hmac.compare_digest(self.headers.get('Authorization','').encode(), ('Bearer '+TOKEN).encode()):
            self.reply({'error':'Unauthorized'},code=401); return
        self.connection.settimeout(10)
        u=urlsplit(self.path); q=parse_qs(u.query); arg=lambda k,d='':q.get(k,[d])[0]
        try:
            if u.path=='/v1/time': self.reply({'epoch':int(time.time())}); return
            if u.path=='/v1/dashboard': self.reply(dashboard()); return
            if u.path=='/v1/catalog':
                k=arg('kind','music')
                if k not in ('music','playlists','pictures'): raise ValueError('kind')
                self.reply(entries(k,arg('q')[:160],max(0,min(MAX_ITEMS,int(arg('offset','0')))))); return
            if u.path=='/v1/playlist': self.reply({'items':playlist(arg('id'))}); return
            if u.path=='/v1/picture':
                pair=inventory('pictures').get(arg('id'))
                if not pair: self.reply({'error':'not found'},code=404); return
                self.reply(picture(pair[1]),'application/octet-stream'); return
            if u.path=='/v1/pcm':
                pair=inventory('music').get(arg('id'))
                if not pair: self.reply({'error':'not found'},code=404); return
                start=max(0,min(86400,int(arg('start','0'))))
                if not STREAMS.acquire(blocking=False): self.reply({'error':'stream busy'},code=503); return
                try: self.stream(pair[1],start)
                finally: STREAMS.release()
                return
            self.reply({'error':'not found'},code=404)
        except (BrokenPipeError,ConnectionResetError,TimeoutError): pass
        except (OSError,ValueError,TypeError,AttributeError,Image.DecompressionBombError):
            self.reply({'error':'Invalid request or source unavailable'},code=400)
    def stream(self,p,start):
        # No shell, no remote inputs, no playlists handed to ffmpeg. Raw PCM s16le.
        proc=subprocess.Popen(['ffmpeg','-nostdin','-v','error','-protocol_whitelist','file,pipe','-ss',str(start),'-i',str(p),'-map','0:a:0','-vn','-sn','-dn','-ac','1','-ar','16000','-f','s16le','pipe:1'],stdout=subprocess.PIPE,stderr=subprocess.DEVNULL)
        try:
            chunk=proc.stdout.read(4096)
            if not chunk: self.reply({'error':'Unable to decode audio'},code=422); return
            self.send_response(200); self.send_header('Content-Type','application/octet-stream'); self.send_header('Transfer-Encoding','chunked'); self.send_header('Connection','close'); self.send_header('Cache-Control','no-store'); self.end_headers(); self.close_connection=True
            while chunk:
                self.wfile.write(f'{len(chunk):X}\r\n'.encode()+chunk+b'\r\n'); chunk=proc.stdout.read(4096)
            if proc.wait(timeout=5)==0: self.wfile.write(b'0\r\n\r\n')
        except (BrokenPipeError,ConnectionResetError,TimeoutError,subprocess.TimeoutExpired): pass
        finally:
            proc.stdout.close()
            if proc.poll() is None: proc.terminate()
            try: proc.wait(timeout=2)
            except subprocess.TimeoutExpired: proc.kill(); proc.wait()


def main():
    if len(TOKEN)<16: raise SystemExit('Set HECTOR_TOKEN to at least 16 characters.')
    server=ThreadingHTTPServer(('0.0.0.0',8090),Handler)
    server.daemon_threads=True
    print('Hector companion listening on port 8090',flush=True)
    server.serve_forever()

if __name__=='__main__': main()
