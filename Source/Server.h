#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <atomic>
#include <array>

// Fila circular: o audio escreve, cada celular le na sua posicao
struct Ring {
    static constexpr int N = 1 << 17;
    std::array<std::atomic<uint32_t>, N> d {};
    std::atomic<uint64_t> w { 0 };
    std::atomic<int> rate { 48000 };
    void push (float l, float r) {
        auto s = [] (float x) { return (uint32_t) (uint16_t) (int16_t) (juce::jlimit (-1.0f, 1.0f, x) * 32767.0f); };
        auto i = w.load (std::memory_order_relaxed);
        d[i % N].store (s (l) | (s (r) << 16), std::memory_order_relaxed);
        w.store (i + 1, std::memory_order_release);
    }
};

static const char* PAGE = R"H(<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Lerdão Check</title><style>body{margin:0;min-height:100vh;display:grid;place-content:center;gap:24px;text-align:center;background:#1c1a18;color:#d8c3a5;font-family:system-ui}
button{font-size:24px;padding:22px 48px;border-radius:14px;border:2px solid #8a4b22;background:#f2c98a;color:#221a12}</style>
<h1>Lerdão Check<br><small>By Meraki</small></h1><button id="b">Ouvir</button><p id="s">Toque em Ouvir e dê play na DAW.</p>
<script>
let c,a;
b.onclick=async()=>{
 if(c){a.abort();c.close();c=null;b.textContent='Ouvir';return}
 if(navigator.audioSession)navigator.audioSession.type='playback';
 const me=c=new (window.AudioContext||window.webkitAudioContext)({sampleRate:__SR__});c.resume();a=new AbortController;b.textContent='Parar';
 try{const rd=(await fetch(location.pathname+'/s',{signal:a.signal})).body.getReader();let rest=new Uint8Array(0),t=0;
  for(;;){const{value,done}=await rd.read();if(done)break;
   const u=new Uint8Array(rest.length+value.length);u.set(rest);u.set(value,rest.length);
   const n=u.length>>2;if(n<1024){rest=u;continue}rest=u.slice(n*4);
   const v=new DataView(u.buffer),buf=me.createBuffer(2,n,__SR__),L=buf.getChannelData(0),R=buf.getChannelData(1);
   for(let i=0;i<n;i++){L[i]=v.getInt16(i*4,true)/32768;R[i]=v.getInt16(i*4+2,true)/32768}
   if(t<me.currentTime+.02)t=me.currentTime+.12;if(t-me.currentTime>.5)continue;
   const src=me.createBufferSource();src.buffer=buf;src.connect(me.destination);src.start(t);t+=buf.duration;s.textContent='Tocando'}
 }catch(e){}
 if(c===me)s.textContent='Conexão encerrada. Recarregue a página.';
};
</script>)H";

struct Client : juce::Thread {
    std::unique_ptr<juce::StreamingSocket> s; Ring& ring; juce::String path; std::atomic<int>& count;
    Client (juce::StreamingSocket* so, Ring& r, juce::String p, std::atomic<int>& c) : Thread ("cli"), s (so), ring (r), path (p), count (c) { startThread(); }
    ~Client() override { stopThread (2000); }
    bool send (const void* data, int n) {
        auto* p = static_cast<const char*> (data);
        while (n > 0) {
            if (threadShouldExit()) return false;
            int r = s->waitUntilReady (false, 100);
            if (r < 0) return false;
            if (r == 0) continue;
            int k = s->write (p, n);
            if (k <= 0) return false;
            p += k; n -= k;
        }
        return true;
    }
    void reply (const juce::String& head, const juce::String& body) {
        auto t = "HTTP/1.1 " + head + "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n" + body;
        send (t.toRawUTF8(), (int) t.getNumBytesAsUTF8());
    }
    void run() override {
        char req[2048] = {};
        if (s->waitUntilReady (true, 2000) != 1 || s->read (req, 2047, false) <= 0) return;
        auto url = juce::String (req).fromFirstOccurrenceOf ("GET ", false, false).upToFirstOccurrenceOf (" ", false, false);
        const int rate = ring.rate;
        if (url == path) { reply ("200 OK\r\nContent-Type: text/html; charset=utf-8", juce::String::fromUTF8 (PAGE).replace ("__SR__", juce::String (rate))); return; }
        if (url != path + "/s") { reply ("404 Not Found", {}); return; }
        reply ("200 OK\r\nContent-Type: application/octet-stream", {});
        ++count;
        uint64_t pos = ring.w.load();
        uint32_t tmp[1024];
        while (! threadShouldExit() && ring.rate == rate) {
            auto w = ring.w.load (std::memory_order_acquire);
            if (w - pos > Ring::N / 2) pos = w - 1024;
            int n = (int) juce::jmin<uint64_t> (w - pos, 1024);
            if (n == 0) { wait (5); continue; }
            for (int i = 0; i < n; ++i) tmp[i] = ring.d[(pos + i) % Ring::N].load (std::memory_order_relaxed);
            if (! send (tmp, n * 4)) break;
            pos += (uint64_t) n;
        }
        --count;
    }
};

struct Server : juce::Thread {
    Ring& ring; juce::StreamingSocket listener; juce::OwnedArray<Client> clients;
    std::atomic<int> count { 0 }; int port = 0;
    juce::String path = "/" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64());
    Server (Ring& r) : Thread ("srv"), ring (r) {
        for (int p = 8750; p < 8770 && port == 0; ++p) if (listener.createListener (p)) port = p;
        if (port != 0) startThread();
    }
    ~Server() override { stopThread (2000); clients.clear(); listener.close(); }
    void run() override {
        while (! threadShouldExit()) {
            for (int i = clients.size(); --i >= 0;) if (! clients[i]->isThreadRunning()) clients.remove (i);
            if (listener.waitUntilReady (true, 200) == 1)
                if (auto* s = listener.waitForNextConnection()) {
                    if (clients.size() < 8) clients.add (new Client (s, ring, path, count)); else delete s;
                }
        }
    }
};
