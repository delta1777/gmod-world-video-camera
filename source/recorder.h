// VCam recorder: MP4 (H.264 + AAC) through Media Foundation, which is part of Windows.
// The camera effect is computed here as well, on a separate thread, so it does not slow the game down.
#pragma once
#define NOMINMAX
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <atomic>
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace vcam {
using Microsoft::WRL::ComPtr;

inline double Now() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return double(c.QuadPart) / double(f.QuadPart);
}

struct Effect {            // everything is 0..1 except mode
    float noise = .35f, lines = .3f, chroma = .4f, vignette = .4f, fade = .3f, jitter = .25f, soft = .4f, glitch = .2f, bright = .5f, contrast = .5f, sat = .5f;   // the last three: .5 = unchanged
    int mode = 0;          // 0 colour, 1 black and white, 2 automatic night
    bool exposure = true;
    bool mic = true;       // sound "as through a camera microphone"
    float gain = 1;        // undoes the volume set in the game options
};

enum class Fmt { RGB, RGBA, BGRA, NV12 };    // NV12: full range, packed by the vcam_pack shader

// ---------------------------------------------------------------- effect
class Processor {
    int w, h; bool hd;
    std::vector<int8_t> noise;
    std::vector<int16_t> yrow, yout, cb, cr, vx;
    std::vector<int> px;
    uint32_t seed = 0x9E3779B9;
    float gain = 1, avg = 100; int darkFrames = 0; bool night = false;
    int bands = 1; bool hard = false; double glitchAt = 3, glitchEnd = 0; float glitchY = 0;
    static const int PAD = 64, NN = 1 << 16;
    uint32_t rnd() { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
    float rf() { return (rnd() & 0xFFFFFF) / 16777216.f; }
public:
    Processor(int W, int H) : w(W), h(H), hd(H >= 720), noise(NN + 8192), yrow(W + PAD * 2), yout(W),
        cb((W / 2) * (H / 2)), cr((W / 2) * (H / 2)), vx(W), px(W / 2 + PAD * 2) {
        for (auto& n : noise) n = int8_t(std::clamp((rf() + rf() + rf() + rf() - 2.f) * 64.f, -127.f, 127.f));
        for (int x = 0; x < w; x++) { float d = (x + .5f) / w * 2 - 1; vx[x] = int16_t(d * d * 128); }
    }
    bool Night() const { return night; }

    void Run(const uint8_t* src, Fmt fmt, const Effect& e, double t, uint8_t* nv12) {
        const bool yuv = fmt == Fmt::NV12;
        const int bpp = yuv ? 1 : fmt == Fmt::RGB ? 3 : 4, ri = fmt == Fmt::BGRA ? 2 : 0, bi = 2 - ri;
        const int KR = hd ? 54 : 77, KG = hd ? 183 : 150, KB = 256 - KR - KG;
        const int UD = hd ? 138 : 144, VD = hd ? 163 : 183;   // 256/(2(1-Kb)), 256/(2(1-Kr))
        const int cw = w / 2, ch = h / 2;

        // exposure: the camera follows the brightness with a delay
        { uint64_t s = 0; int n = 0;
          for (int y = 4; y < h; y += 8) { const uint8_t* p = src + size_t(y) * w * bpp;
            for (int x = 4; x < w; x += 8, n++) { const uint8_t* q = p + x * bpp; s += yuv ? *q : (KR * q[ri] + KG * q[1] + KB * q[bi]) >> 8; } }
          avg = n ? float(s) / n : 0; }
        if (e.mode == 2) {
            if (!night) { darkFrames = avg < 26 ? darkFrames + 1 : 0; if (darkFrames > 20) { night = true; darkFrames = 0; } }
            else { darkFrames = avg > 45 ? darkFrames + 1 : 0; if (darkFrames > 20) { night = false; darkFrames = 0; } }
        } else night = false;
        float want = e.exposure ? std::clamp(105.f / std::max(avg, 1.f), .8f, night ? 3.2f : 1.45f) : 1.f;
        gain += (want - gain) * .06f;

        uint8_t lut[256];
        for (int i = 0; i < 256; i++) {
            float v = i / 255.f * gain;
            v = (v - .5f) * std::pow(4.f, e.contrast - .5f) + .5f + (e.bright - .5f) * .8f; v = std::max(v, 0.f);
            v = v < .8f ? v : .8f + (1 - std::exp(-(v - .8f) * 5)) * .2f;     // soft highlights
            float s = v * v * (3 - 2 * v);
            v = v + (s - v) * .35f * e.fade;                                 // contrast of a cheap sensor
            v = v * (1 - .07f * e.fade) + .055f * e.fade;                      // raised blacks
            lut[i] = uint8_t(std::clamp(v, 0.f, 1.f) * 255 + .5f);
        }

        // interference: more often and stronger with a higher slider, from one band to a lost picture
        const float G = e.glitch;
        if (G > .01f) glitchAt = std::min(glitchAt, t + 24 - 22 * G);
        if (G > .01f && t > glitchAt) { glitchEnd = t + .12 + rf() * (.25 + .6 * G); glitchAt = glitchEnd + (1.2 - G) * (2 + rf() * 18); glitchY = rf(); bands = 1 + int(rf() * G * 5); hard = G > .5f && rf() < G * .7f; }
        const bool glitch = G > .01f && t < glitchEnd;
        const int roll = glitch && hard ? int(h * .5 * G * std::max(0., glitchEnd - t)) % h : 0;
        const int gy = int((glitchY + (glitchEnd - t) * .5) * h) % h, gh = std::max(6, h / 26);
        const int nAmp = int(e.noise * (night ? 150 : 80));
        const int softK = int(e.soft * 170), ringK = int(e.soft * 60);
        const float hum = float(std::fmod(t * .11, 1.0));

        for (int y = 0; y < h; y++) {
            const uint8_t* p = src + size_t((y + roll) % h) * w * bpp;
            int16_t* r = yrow.data() + PAD;
            if (yuv) for (int x = 0; x < w; x++) r[x] = p[x];
            else if (bpp == 3) for (int x = 0; x < w; x++) r[x] = int16_t((KR * p[x * 3] + KG * p[x * 3 + 1] + KB * p[x * 3 + 2]) >> 8);
            else for (int x = 0; x < w; x++) r[x] = int16_t((KR * p[x * 4 + ri] + KG * p[x * 4 + 1] + KB * p[x * 4 + bi]) >> 8);
            for (int i = 0; i < PAD; i++) { r[-1 - i] = r[0]; r[w + i] = r[w - 1]; }

            // line jitter and interference
            float sh = (std::sin(y * .021f + float(t) * 3.1f) * .9f + (rf() - .5f) * 1.3f) * e.jitter * w / 1280.f;
            bool inG = false; int gp = 0;
            if (glitch) for (int k = 0; k < bands && !inG; k++) { gp = (y - gy - k * h * 2 / 7 % h + 2 * h) % h; inG = gp < gh; }
            if (inG) sh += (rf() * .6f + .4f) * (14 + 70 * G) * std::sin(gp * 3.1416f / gh);
            if (glitch && hard) sh += std::sin(y * .05f + float(t) * 40) * 9 * G;
            const int16_t* s = r + std::clamp(int(std::lround(sh)), -40, 40);

            const int8_t* nz = noise.data() + (rnd() & (NN - 1));
            float hb = std::fabs(float(y) / h - hum); hb = std::min(hb, 1 - hb);
            const int humK = int(std::max(0.f, 1 - hb * 7) * 7 * e.lines);
            const int lineK = 256 - ((y >> (h > 800 ? 1 : 0)) & 1 ? int(e.lines * 46) : 0);
            const float dy = (y + .5f) / h * 2 - 1;
            const int vyK = int(dy * dy * 128), vigK = int(e.vignette * 120);
            const int na = inG ? nAmp + int(60 + 190 * G) : nAmp;
            uint8_t* out = nv12 + size_t(y) * w;
            int16_t* o = yout.data();
            for (int x = 0; x < w; x++) {
                int c = s[x], b = (s[x - 2] + s[x - 1] + s[x + 1] + s[x + 2]) >> 2;
                int v = c + (((b - c) * softK) >> 8) + (((c - s[x - 5]) * ringK) >> 8);
                o[x] = int16_t(std::min(255, std::max(0, v)));
            }
            for (int x = 0; x < w; x++) o[x] = lut[o[x]];
            const int16_t* vv = vx.data();
            for (int x = 0; x < w; x++) {
                int v = o[x];
                v = (v * (256 - (((vv[x] + vyK) * vigK) >> 8))) >> 8;
                v = ((v + humK) * lineK) >> 8;
                v += (nz[x] * na * (420 - v)) >> 16;
                v = std::min(255, std::max(0, v));
                out[x] = uint8_t(16 + ((v * 220) >> 8));
            }
        }

        // colour: a quarter of the points, blurred and shifted sideways as on analogue tape
        uint8_t* uv = nv12 + size_t(w) * h;
        const bool mono = e.mode == 1 || night;
        if (mono) { memset(uv, 128, size_t(cw) * ch * 2); return; }
        const int R = int(e.chroma * 7 * w / 1280.f + .5f), shift = int(e.chroma * 4 * w / 1280.f + .5f);
        const int sat = glitch && hard && (int(t * 14) & 1) ? 0 : int(256 * (1 - .38f * e.fade) * e.sat * 2), tintU = int(3 * e.fade), tintV = int(-4 * e.fade);
        const int cn = int(e.noise * 44);
        std::vector<int>& row = px;
        for (int y = 0; y < ch; y++) {
            const uint8_t* p = src + size_t(((y + roll / 2) % ch) * 2) * w * bpp; const size_t st = size_t(w) * bpp;
            uint8_t* o = uv + size_t(y) * w;
            const int8_t* nz = noise.data() + (rnd() & (NN - 1));
            int16_t* U = cb.data(); int16_t* V = cr.data();
            if (yuv) { const uint8_t* q = src + size_t(w) * h + size_t((y + roll / 2) % ch) * w; for (int x = 0; x < cw; x++) { U[x] = int16_t(q[x * 2] - 128); V[x] = int16_t(q[x * 2 + 1] - 128); } }
            else for (int x = 0; x < cw; x++) {
                const uint8_t* q = p + size_t(x) * 2 * bpp;
                int r = q[ri] + q[ri + bpp] + q[ri + st] + q[ri + st + bpp];
                int g = q[1] + q[1 + bpp] + q[1 + st] + q[1 + st + bpp];
                int b = q[bi] + q[bi + bpp] + q[bi + st] + q[bi + st + bpp];
                int Y = (KR * r + KG * g + KB * b) >> 8;
                U[x] = int16_t(((b - Y) * UD) >> 10); V[x] = int16_t(((r - Y) * VD) >> 10);
            }
            for (int k = 0; k < 2; k++) {
                const int16_t* c = k ? V : U; int* e2 = row.data() + PAD;
                for (int x = 0; x < cw; x++) e2[x] = c[x];
                for (int i = 0; i < PAD; i++) { e2[-1 - i] = e2[0]; e2[cw + i] = e2[cw - 1]; }
                int sum = 0; for (int i = -R; i <= R; i++) sum += e2[i - shift];
                const int inv = 65536 / (2 * R + 1), tint = k ? tintV : tintU;
                for (int x = 0; x < cw; x++) {
                    int v = (sum * inv) >> 16;
                    v = ((v * sat) >> 8) + tint + ((nz[(x >> 2) + k * 1024] * cn) >> 9);
                    v = std::min(127, std::max(-127, v));
                    o[x * 2 + k] = uint8_t(128 + ((v * 225) >> 8));
                    sum += e2[x + R + 1 - shift] - e2[x - R - shift];
                }
            }
        }
    }
};

// ---------------------------------------------------------------- sound of this game only (process loopback)
class AudioCapture {
    struct Handler : public IActivateAudioInterfaceCompletionHandler, public IAgileObject {
        std::atomic<ULONG> rc{ 1 }; HANDLE ev = CreateEventW(0, TRUE, FALSE, 0);
        ~Handler() { CloseHandle(ev); }
        STDMETHODIMP QueryInterface(REFIID i, void** p) override {
            if (i == __uuidof(IUnknown) || i == __uuidof(IActivateAudioInterfaceCompletionHandler)) *p = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
            else if (i == __uuidof(IAgileObject)) *p = static_cast<IAgileObject*>(this);
            else { *p = nullptr; return E_NOINTERFACE; }
            AddRef(); return S_OK;
        }
        STDMETHODIMP_(ULONG) AddRef() override { return ++rc; }
        STDMETHODIMP_(ULONG) Release() override { ULONG n = --rc; if (!n) delete this; return n; }
        STDMETHODIMP ActivateCompleted(IActivateAudioInterfaceAsyncOperation*) override { SetEvent(ev); return S_OK; }
    };
    std::thread th; std::atomic<bool> quit{ false };
    std::mutex m; std::deque<float> fifo; bool primed = false;

    void Loop() {
        CoInitializeEx(0, COINIT_MULTITHREADED);
        [&] {
            AUDIOCLIENT_ACTIVATION_PARAMS ap{}; ap.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
            ap.ProcessLoopbackParams.TargetProcessId = GetCurrentProcessId();
            ap.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
            PROPVARIANT pv{}; pv.vt = VT_BLOB; pv.blob.cbSize = sizeof(ap); pv.blob.pBlobData = (BYTE*)&ap;
            ComPtr<Handler> hd; hd.Attach(new Handler);
            ComPtr<IActivateAudioInterfaceAsyncOperation> op;
            if (FAILED(hr = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &pv, hd.Get(), &op))) return;
            if (WaitForSingleObject(hd->ev, 5000) != WAIT_OBJECT_0) { hr = E_FAIL; return; }
            HRESULT ar = E_FAIL; ComPtr<IUnknown> u; op->GetActivateResult(&ar, &u);
            if (FAILED(ar)) { hr = ar; return; }
            ComPtr<IAudioClient> ac; if (FAILED(hr = u.As(&ac))) return;
            WAVEFORMATEX wf{}; wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT; wf.nChannels = 2; wf.nSamplesPerSec = 48000; wf.wBitsPerSample = 32; wf.nBlockAlign = 8; wf.nAvgBytesPerSec = 384000;
            if (FAILED(hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM, 2000000, 0, &wf, 0))) return;
            HANDLE ev = CreateEventW(0, FALSE, FALSE, 0); ac->SetEventHandle(ev);
            ComPtr<IAudioCaptureClient> cc;
            if (SUCCEEDED(hr = ac->GetService(IID_PPV_ARGS(&cc))) && SUCCEEDED(hr = ac->Start())) {
                while (!quit) {
                    WaitForSingleObject(ev, 100);
                    UINT32 n = 0;
                    while (!quit && SUCCEEDED(cc->GetNextPacketSize(&n)) && n) {
                        BYTE* d; UINT32 fr; DWORD fl;
                        if (FAILED(cc->GetBuffer(&d, &fr, &fl, 0, 0))) break;
                        { std::lock_guard<std::mutex> l(m); const float* s = (const float*)d;
                          if (fl & AUDCLNT_BUFFERFLAGS_SILENT) fifo.insert(fifo.end(), fr * 2, 0.f); else fifo.insert(fifo.end(), s, s + fr * 2);
                          if (fifo.size() > 48000 * 2 * 3) fifo.erase(fifo.begin(), fifo.end() - 9600); }
                        cc->ReleaseBuffer(fr);
                    }
                }
                ac->Stop();
            }
            CloseHandle(ev);
        }();
        CoUninitialize();
    }
public:
    std::atomic<HRESULT> hr{ S_OK };
    std::atomic<double> slack{ 0 };     // how much sound piles up between rare frames
    void Start() { th = std::thread([this] { Loop(); }); }
    ~AudioCapture() { quit = true; if (th.joinable()) th.join(); }
    void Reset() { std::lock_guard<std::mutex> l(m); fifo.clear(); primed = false; }
    void Read(float* out, size_t frames) {   // too little data: silence, too much: trim
        std::lock_guard<std::mutex> l(m); size_t n = frames * 2;
        if (fifo.size() > size_t(48000 * 2 * (.4 + slack))) fifo.erase(fifo.begin(), fifo.end() - (n + 9600));
        if (!primed && fifo.size() >= n + 4800) primed = true;
        if (!primed || fifo.size() < n) { primed = false; std::fill(out, out + n, 0.f); return; }
        std::copy(fifo.begin(), fifo.begin() + n, out); fifo.erase(fifo.begin(), fifo.begin() + n);
    }
};

// ---------------------------------------------------------------- recording
class Recorder {
    struct Item { std::vector<uint8_t> d; Fmt f; double t; Effect e; long long idx; };
    std::vector<float> snd; std::vector<uint8_t> cur; int filled = 0; std::atomic<long long> endIdx{ 0 };
    std::thread th; std::mutex m; std::condition_variable cv;
    std::deque<Item> q; std::vector<std::vector<uint8_t>> pool; bool stop = false;
    ComPtr<IMFSinkWriter> sw; DWORD vs = 0, as = 0;

    HRESULT Open(bool hw) {
        sw.Reset(); ComPtr<IMFAttributes> a; MFCreateAttributes(&a, 4);
        a->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, hw);
        if (safe) a->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_FMPEG4);
        HRESULT r = MFCreateSinkWriterFromURL(path.c_str(), 0, a.Get(), &sw); if (FAILED(r)) return r;
        ComPtr<IMFMediaType> o, i; MFCreateMediaType(&o); MFCreateMediaType(&i);
        const UINT32 mtx = h >= 720 ? MFVideoTransferMatrix_BT709 : MFVideoTransferMatrix_BT601;
        for (auto t : { o.Get(), i.Get() }) {
            t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            MFSetAttributeSize(t, MF_MT_FRAME_SIZE, w, h); MFSetAttributeRatio(t, MF_MT_FRAME_RATE, fps, 1); MFSetAttributeRatio(t, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            t->SetUINT32(MF_MT_YUV_MATRIX, mtx); t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        }
        o->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264); o->SetUINT32(MF_MT_AVG_BITRATE, kbps * 1000); o->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        i->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12); i->SetUINT32(MF_MT_DEFAULT_STRIDE, w);
        if (FAILED(r = sw->AddStream(o.Get(), &vs)) || FAILED(r = sw->SetInputMediaType(vs, i.Get(), 0))) return r;
        if (audio) {
            ComPtr<IMFMediaType> ao, ai; MFCreateMediaType(&ao); MFCreateMediaType(&ai);
            for (auto t : { ao.Get(), ai.Get() }) { t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16); t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000); t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2); }
            ao->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC); ao->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 20000);
            ai->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM); ai->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4); ai->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 192000);
            if (FAILED(r = sw->AddStream(ao.Get(), &as)) || FAILED(r = sw->SetInputMediaType(as, ai.Get(), 0))) return r;
        }
        return sw->BeginWriting();
    }
    // While recording, the file is fragmented and survives a game crash. At the end the same compressed
    // frames are moved, without re-encoding, into a plain MP4 that every player and editor understands.
    void Remux() {
        std::wstring tmp = path + L".tmp"; HRESULT r;
        r = [&]() -> HRESULT {
            ComPtr<IMFSourceReader> rd; ComPtr<IMFSinkWriter> wr; ComPtr<IMFAttributes> a; HRESULT r;
            if (FAILED(r = MFCreateSourceReaderFromURL(path.c_str(), 0, &rd))) return r;
            MFCreateAttributes(&a, 2); a->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4); a->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, 1);
            if (FAILED(r = MFCreateSinkWriterFromURL(tmp.c_str(), 0, a.Get(), &wr))) return r;
            DWORD n = 0, map[4]{}; bool isVid[4]{}; rd->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
            for (; n < 4; n++) { ComPtr<IMFMediaType> t; if (FAILED(rd->GetNativeMediaType(n, 0, &t))) break; rd->SetStreamSelection(n, TRUE); GUID mt{}; t->GetGUID(MF_MT_MAJOR_TYPE, &mt); isVid[n] = mt == MFMediaType_Video;
                if (FAILED(r = rd->SetCurrentMediaType(n, 0, t.Get())) || FAILED(r = wr->AddStream(t.Get(), &map[n])) || FAILED(r = wr->SetInputMediaType(map[n], t.Get(), 0))) return r; }
            if (!n) return E_FAIL; if (FAILED(r = wr->BeginWriting())) return r;
            long long vid = 0; DWORD ended = 0;
            while (ended < n) { DWORD i = 0, fl = 0; LONGLONG ts; ComPtr<IMFSample> s;
                if (FAILED(r = rd->ReadSample(DWORD(MF_SOURCE_READER_ANY_STREAM), 0, &i, &fl, &ts, &s))) return r;
                if (fl & MF_SOURCE_READERF_ERROR) return E_FAIL; if (fl & MF_SOURCE_READERF_ENDOFSTREAM) ended++;
                if (s && i < n) { if (FAILED(r = wr->WriteSample(map[i], s.Get()))) return r; if (isVid[i]) vid++; } }
            if (vid != frames) return E_FAIL;
            return wr->Finalize();
        }();
        if (FAILED(r) || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) { remuxErr = FAILED(r) ? r : HRESULT_FROM_WIN32(GetLastError()); DeleteFileW(tmp.c_str()); }
    }
    HRESULT Write(DWORD s, const void* d, size_t n, LONGLONG t, LONGLONG dur) {
        ComPtr<IMFMediaBuffer> b; HRESULT r = MFCreateMemoryBuffer(DWORD(n), &b); if (FAILED(r)) return r;
        BYTE* p; if (FAILED(r = b->Lock(&p, 0, 0))) return r; memcpy(p, d, n); b->Unlock(); b->SetCurrentLength(DWORD(n));
        ComPtr<IMFSample> x; MFCreateSample(&x); x->AddBuffer(b.Get()); x->SetSampleTime(t); x->SetSampleDuration(dur);
        return sw->WriteSample(s, x.Get());
    }
    void Fail(HRESULT r, const char* what) { char b[96]; sprintf_s(b, "%s (0x%08X)", what, unsigned(r)); std::lock_guard<std::mutex> l(m); err = b; failed = true; }

    void Loop() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        CoInitializeEx(0, COINIT_MULTITHREADED); MFStartup(MF_VERSION);
        {
            HRESULT r = Open(true); hardware = SUCCEEDED(r);
            if (FAILED(r)) { sw.Reset(); r = Open(false); }
            std::unique_ptr<AudioCapture> ac;
            if (FAILED(r)) Fail(r, "encoder"); else { opened = true; if (audio) { ac = std::make_unique<AudioCapture>(); ac->Start(); } }
            Processor pr(w, h); std::vector<uint8_t> nv(size_t(w) * h * 3 / 2); std::vector<int16_t> pcm; std::vector<float> fl;
            Effect lastFx; double last = 0, line = 0, effSum = 0; LONGLONG slot = -1, aPos = 0, base = 0; double nextDisk = 0;
            float lpS = 0, hpS = 0, hpX = 0;
            while (!failed) {
                Item it;
                { std::unique_lock<std::mutex> l(m); cv.wait(l, [&] { return stop || !q.empty(); }); if (q.empty()) break; it = std::move(q.front()); q.pop_front(); }
                if (ac && (slot < 0 || it.t - last > 2.0)) ac->Reset();
                if (ac) ac->slack = slot < 0 ? 0 : std::min(it.t - last, 2.0);   // old sound is useless after a game pause
                last = it.t; lastFx = it.e;
                LONGLONG want = it.idx; if (slot < 0) base = want;
                want -= base; if (want <= slot) { Recycle(it); continue; }
                if (want > slot + fps * 2 && slot >= 0) { base += want - slot - 1; want = slot + 1; }
                line = double(want) / fps;
                double t0 = Now();
                if (slot >= 0) while (slot < want - 1 && !failed) { slot++; dup++; Put(nv, slot, ac.get(), pcm, aPos, it.e, lpS, hpS, hpX); }
                pr.Run(it.d.data(), it.f, it.e, line, nv.data()); night = pr.Night();
                effSum += Now() - t0; slot = want; Put(nv, slot, ac.get(), pcm, aPos, it.e, lpS, hpS, hpX);
                frames = slot + 1; effMs = effSum * 1000 / double(slot + 1);
                if (ac && FAILED(ac->hr)) audioErr = ac->hr.load();
                Recycle(it);
                if (Now() > nextDisk) { nextDisk = Now() + 2; ULARGE_INTEGER fr; std::wstring d = path.substr(0, path.find_last_of(L"\\/") + 1);
                    if (GetDiskFreeSpaceExW(d.c_str(), &fr, 0, 0) && fr.QuadPart < 500ull << 20) Fail(0, "disk full"); }
            }
            // hold the last picture until the stop, otherwise a low camera rate makes the file shorter
            if (!failed && slot >= 0) for (LONGLONG e = std::min<LONGLONG>(endIdx - base, slot + fps * 2); slot + 1 < e && !failed; frames = slot + 1) { slot++; dup++; Put(nv, slot, ac.get(), pcm, aPos, lastFx, lpS, hpS, hpX); }
            ac.reset();
            if (opened) { r = frames > 0 ? sw->Finalize() : S_OK; if (FAILED(r) && !failed) Fail(r, "finalize"); }
            sw.Reset(); if (opened && frames > 0 && !failed) Remux();
            if (opened && frames == 0) DeleteFileW(path.c_str());
        }
        MFShutdown(); CoUninitialize(); done = true;
    }
    void Put(std::vector<uint8_t>& nv, LONGLONG s, AudioCapture* ac, std::vector<int16_t>& pcm, LONGLONG& aPos, const Effect& e, float& lp, float& hp, float& hx) {
        LONGLONG a = s * 10000000 / fps, b = (s + 1) * 10000000 / fps;
        HRESULT r = Write(vs, nv.data(), nv.size(), a, b - a); if (FAILED(r)) return Fail(r, "video");
        if (!ac) return;
        LONGLONG end = (s + 1) * 48000 / fps; size_t n = size_t(end - aPos); pcm.resize(n * 2); snd.resize(n * 2); ac->Read(snd.data(), n);
        for (size_t i = 0; i < n; i++) {
            float l = snd[i * 2] * e.gain, q = snd[i * 2 + 1] * e.gain;
            if (e.mic) {       // mono without lows and highs, like a built-in microphone
                float x = (l + q) * .5f; hp = .965f * (hp + x - hx); hx = x; lp += (hp - lp) * .42f; l = q = lp * 1.35f;
            }
            auto lim = [](float v) { float a = std::fabs(v); if (a > .7f) v = std::copysign(.7f + .28f * std::tanh((a - .7f) / .28f), v); return int16_t(v * 32767); };
            pcm[i * 2] = lim(l); pcm[i * 2 + 1] = lim(q);
        }
        r = Write(as, pcm.data(), n * 4, aPos * 10000000 / 48000, LONGLONG(n) * 10000000 / 48000); if (FAILED(r)) return Fail(r, "audio");
        aPos = end;
    }
    void Recycle(Item& i) { std::lock_guard<std::mutex> l(m); if (pool.size() < 4) pool.push_back(std::move(i.d)); }
public:
    std::wstring path; int w, h, fps, kbps; bool audio, safe; std::string err;
    std::atomic<bool> failed{ false }, done{ false }, opened{ false }, hardware{ false }, night{ false };
    std::atomic<long long> frames{ 0 }, dup{ 0 }, dropped{ 0 }; std::atomic<double> effMs{ 0 }; std::atomic<HRESULT> audioErr{ S_OK }, remuxErr{ S_OK };

    Recorder(std::wstring p, int W, int H, int F, int K, bool A, bool S) : path(std::move(p)), w(W), h(H), fps(F), kbps(K), audio(A), safe(S) { th = std::thread([this] { Loop(); }); }
    ~Recorder() { Stop(); if (th.joinable()) th.join(); }
    void Stop(long long end = 0) { { std::lock_guard<std::mutex> l(m); if (!stop) endIdx = end; stop = true; } cv.notify_all(); }
    std::string Error() { std::lock_guard<std::mutex> l(m); return err; }
    // A picture arrives in strips from top to bottom, which spreads the GPU read-back over several game frames.
    bool Push(const void* d, size_t n, Fmt f, const Effect& e, long long idx, int y) {
        const size_t st = size_t(w) * (f == Fmt::NV12 ? 1 : f == Fmt::RGB ? 3 : 4); const int rows = int(n / st), all = f == Fmt::NV12 ? h * 3 / 2 : h;
        if (n % st || !rows || y < 0 || y + rows > all || failed) return false;
        if (y == 0) { std::lock_guard<std::mutex> l(m); if (cur.empty() && !pool.empty()) { cur = std::move(pool.back()); pool.pop_back(); } filled = 0; }
        if (y != filled) return false;
        if (cur.size() != st * all) cur.resize(st * all);
        memcpy(cur.data() + st * y, d, n); filled = y + rows;
        if (filled < all) return true;
        { std::lock_guard<std::mutex> l(m); filled = 0; if (stop) return false; if (q.size() >= (opened ? 6u : 24u)) { dropped++; return true; }
          q.push_back({ std::move(cur), f, Now(), e, idx }); cur.clear(); }
        cv.notify_one(); return true;
    }
};
}
