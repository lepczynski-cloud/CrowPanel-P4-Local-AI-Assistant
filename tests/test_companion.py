"""Local integration test: actual HTTP, FFmpeg PCM, image bytes, playlists, auth."""
import importlib.util, json, os, subprocess, sys, tempfile, threading, unittest, urllib.request, urllib.error, wave, struct
from pathlib import Path
from PIL import Image
ROOT=Path(__file__).resolve().parents[1]
class TestCompanion(unittest.TestCase):
    def test_api(self):
        with tempfile.TemporaryDirectory() as temp:
            base=Path(temp);music=base/'music';pictures=base/'pictures';music.mkdir();pictures.mkdir();(music/'Album').mkdir()
            f=music/'Album'/'Sample.wav'
            with wave.open(str(f),'wb') as w:
                w.setnchannels(1);w.setsampwidth(2);w.setframerate(16000);w.writeframes(struct.pack('<h',1234)*16000)
            (music/'evening.m3u').write_text('#EXTM3U\nAlbum/Sample.wav\n../private.wav\nhttp://example.invalid/no.wav\n');(base/'private.wav').write_bytes(b'secret');(music/'escape.wav').symlink_to(base/'private.wav')
            Image.new('RGB',(800,400),(255,0,0)).save(pictures/'mountains.png')
            dash=base/'dashboard.json';dash.write_text(json.dumps({'cards':[{'label':'CPU','value':'32%','percent':32}]}))
            os.environ.update(MUSIC_DIR=str(music),PICTURES_DIR=str(pictures),DASHBOARD_FILE=str(dash),HECTOR_TOKEN='test-only-example-token')
            spec=importlib.util.spec_from_file_location('hector_server',ROOT/'backend/companion/server.py');m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
            server=m.ThreadingHTTPServer(('127.0.0.1',0),m.Handler);thread=threading.Thread(target=server.serve_forever,daemon=True);thread.start();url=f'http://127.0.0.1:{server.server_port}'
            def get(path,auth=True):
                req=urllib.request.Request(url+path,headers={'Authorization':'Bearer test-only-example-token'} if auth else {})
                with urllib.request.urlopen(req,timeout=12) as res:return res.read()
            try:
                with self.assertRaises(urllib.error.HTTPError) as err:get('/v1/time',False)
                self.assertEqual(err.exception.code,401)
                self.assertGreater(json.loads(get('/v1/time'))['epoch'],1700000000)
                tracks=json.loads(get('/v1/catalog?kind=music'));self.assertEqual(tracks['total'],1)
                self.assertEqual(json.loads(get('/v1/catalog?kind=music&q=sample'))['total'],1)
                self.assertEqual(json.loads(get('/v1/catalog?kind=music&q=escape'))['total'],0)
                key=tracks['items'][0]['id'];lists=json.loads(get('/v1/catalog?kind=playlists'))['items'];self.assertEqual(len(lists),1)
                self.assertEqual(json.loads(get('/v1/playlist?id='+lists[0]['id']))['items'][0]['id'],key)
                self.assertEqual(len(json.loads(get('/v1/playlist?id='+lists[0]['id']))['items']),1)
                pcm=get('/v1/pcm?id='+key);self.assertEqual(len(pcm),32000);self.assertEqual(struct.unpack_from('<h',pcm)[0],1234)
                pics=json.loads(get('/v1/catalog?kind=pictures&q=mountains'));pix=get('/v1/picture?id='+pics['items'][0]['id']);self.assertEqual(len(pix),588*294*2);self.assertEqual(pix[0:2],b'\x00\xf8')
                self.assertEqual(json.loads(get('/v1/dashboard'))['cards'][0]['percent'],32)
                with self.assertRaises(urllib.error.HTTPError) as err:get('/v1/picture?id=../../private.wav')
                self.assertEqual(err.exception.code,404)
            finally:server.shutdown();server.server_close();thread.join(timeout=3)
if __name__=='__main__':unittest.main()
