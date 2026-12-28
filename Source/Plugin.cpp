#include "Server.h"
#include "BinaryData.h"
#include "qrcodegen.hpp"

struct Proc : juce::AudioProcessor {
    Ring ring; Server server { ring };
    juce::AudioParameterFloat* in; juce::AudioParameterFloat* out; juce::AudioParameterInt* head;
    std::atomic<float> vu[2] {}; std::atomic<bool> clip[2] {}; std::atomic<uint32_t> blocks { 0 };
    double y[2] {}, v[2] {}, sr = 48000;
    Proc() : AudioProcessor (BusesProperties().withInput ("In", juce::AudioChannelSet::stereo()).withOutput ("Out", juce::AudioChannelSet::stereo())) {
        addParameter (in = new juce::AudioParameterFloat ({ "in", 1 }, "Input Volume", -60.0f, 12.0f, 0.0f));
        addParameter (out = new juce::AudioParameterFloat ({ "out", 1 }, "Output Volume", -60.0f, 6.0f, 0.0f));
        addParameter (head = new juce::AudioParameterInt ({ "head", 1 }, "VU Headroom", 4, 26, 18));
    }
    void prepareToPlay (double s, int) override { sr = s; ring.rate = (int) s; }
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& l) const override {
        return l.getMainInputChannelSet() == l.getMainOutputChannelSet() && (l.getMainOutputChannels() == 1 || l.getMainOutputChannels() == 2);
    }
    // O buffer da DAW nunca e alterado: os faders agem so na copia do celular
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override {
        const int chans = b.getNumChannels();
        if (chans == 0 || isNonRealtime()) return;
        const float gi = juce::Decibels::decibelsToGain (in->get(), -60.0f), go = juce::Decibels::decibelsToGain (out->get(), -60.0f);
        const double wn = 13.5, z = 0.81, dt = 1.0 / sr;   // VU: ~300 ms, leve ultrapassagem
        for (int i = 0; i < b.getNumSamples(); ++i) {
            float x[2] = { b.getSample (0, i) * gi, b.getSample (chans - 1, i) * gi };
            for (int c = 0; c < 2; ++c) {
                v[c] += dt * (wn * wn * (std::abs (x[c]) - y[c]) - 2.0 * z * wn * v[c]);
                y[c] += dt * v[c];
                if (std::abs (x[c]) >= 1.0f) clip[c] = true;
            }
            ring.push (x[0] * go, x[1] * go);
        }
        for (int c = 0; c < 2; ++c) vu[c] = (float) y[c];
        ++blocks;
    }
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Lerdao Check"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& m) override {
        juce::MemoryOutputStream o (m, false);
        o.writeFloat (in->get()); o.writeFloat (out->get()); o.writeInt (head->get());
    }
    void setStateInformation (const void* d, int n) override {
        if (n < 12) return;
        juce::MemoryInputStream s (d, (size_t) n, false);
        *in = s.readFloat(); *out = s.readFloat(); *head = s.readInt();
    }
};

struct Editor : juce::AudioProcessorEditor, juce::Timer {
    Proc& p;
    juce::Image bg = juce::ImageCache::getFromMemory (BinaryData::fundo_png, BinaryData::fundo_pngSize);
    juce::Image knob = juce::ImageCache::getFromMemory (BinaryData::botao_png, BinaryData::botao_pngSize);
    juce::StringArray ips; int ip = 0, drag = -1, idle = 0; uint32_t last = 0; float level[2] {};
    Editor (Proc& pr) : AudioProcessorEditor (pr), p (pr) {
        for (auto& a : juce::IPAddress::getAllAddresses (false)) {
            auto s = a.toString();
            if (s.startsWith ("192.168.") && ! s.startsWith ("192.168.56.")) ips.insert (0, s);
            else if (s.startsWith ("10.") || s.startsWith ("172.") || s.startsWith ("192.168.")) ips.add (s);
        }
        setSize (544, 508); startTimerHz (60);
    }
    juce::String url() const { return "http://" + ips[ip] + ":" + juce::String (p.server.port) + p.server.path; }
    void timerCallback() override {
        auto b = p.blocks.load(); idle = b == last ? idle + 1 : 0; last = b;
        for (int c = 0; c < 2; ++c) level[c] = idle > 15 ? level[c] * 0.85f : p.vu[c].load();
        repaint();
    }
    void text (juce::Graphics& g, const juce::String& t, int x, int yy, int w, int h, float size, juce::Colour c, int j = juce::Justification::centred) {
        g.setColour (c); g.setFont (juce::FontOptions (size, juce::Font::bold)); g.drawText (t, x, yy, w, h, j, false);
    }
    static float faderY (float db, float top) { return db >= 0 ? 727.0f - 102.0f * db / top : 727.0f + 138.0f * (-db / 60.0f); }
    void paint (juce::Graphics& g) override {
        g.addTransform (juce::AffineTransform::translation (-83.0f, -112.0f).scaled (0.5f));
        g.drawImageAt (bg, 83, 112);
        const juce::Colour cream (0xffd8c3a5), blue (0xff2f8cff);
        text (g, juce::String::fromUTF8 ("LERDÃO CHECK"), 320, 192, 612, 56, 54, cream);
        text (g, "BY MERAKI", 320, 248, 612, 26, 22, cream);

        const float db[] = { -30, -20, -10, -7, -5, -3, 0, 3, 4 };
        const float px[] = { 262, 287, 343, 372, 412, 452, 500, 548, 560 };
        const float py[] = { 398, 381, 357, 352, 350, 355, 363, 384, 390 };
        for (int c = 0; c < 2; ++c) {
            float val = juce::jlimit (-30.0f, 4.0f, juce::Decibels::gainToDecibels (level[c] * juce::MathConstants<float>::halfPi, -90.0f) + (float) p.head->get());
            int i = 0; while (i < 7 && val > db[i + 1]) ++i;
            float t = (val - db[i]) / (db[i + 1] - db[i]), dx = c * 432.0f;
            juce::Point<float> tip (px[i] + t * (px[i + 1] - px[i]) + dx, py[i] + t * (py[i + 1] - py[i])), pivot (412 + dx, 495);
            auto base = pivot + (tip - pivot) * ((495.0f - 428.0f) / (495.0f - tip.y));
            g.setColour (juce::Colour (0xff1a120a)); g.drawLine ({ base, tip }, 3.5f);
            g.setColour (p.clip[c] ? juce::Colours::red : juce::Colour (0x55501010));
            g.fillEllipse (560 + dx, 408, 12, 12);
        }
        text (g, "0 VU = -" + juce::String (p.head->get()) + " dBFS", 480, 455, 294, 24, 20, cream);

        juce::AudioParameterFloat* f[] = { p.in, p.out };
        for (int k = 0; k < 2; ++k) {
            float val = f[k]->get(), yy = faderY (val, k == 0 ? 12.0f : 6.0f);
            int x = k == 0 ? 226 : 962;
            g.drawImageAt (knob, x, (int) yy - 39);
            text (g, val <= -59.9f ? juce::String ("MUDO") : juce::String (val, 1) + " dB", x - 20, 908, 112, 24, 20, cream);
        }

        const bool ok = p.server.port != 0 && ips.size() > 0;
        if (ok) {
            auto q = qrcodegen::QrCode::encodeText (url().toRawUTF8(), qrcodegen::QrCode::Ecc::MEDIUM);
            g.setColour (juce::Colour (0xfff5efe6)); g.fillRoundedRectangle (491, 583, 273, 271, 14);
            float cell = 241.0f / q.getSize();
            g.setColour (juce::Colours::black);
            for (int i = 0; i < q.getSize(); ++i)
                for (int j = 0; j < q.getSize(); ++j)
                    if (q.getModule (i, j)) g.fillRect (507 + i * cell, 598 + j * cell, cell + 0.3f, cell + 0.3f);
        } else {
            g.setColour (juce::Colour (0xff141210)); g.fillRoundedRectangle (920, 197, 132, 52, 26);
            text (g, "ERRO", 920, 197, 132, 52, 24, juce::Colours::red);
        }
        const bool on = p.server.count > 0;
        g.setColour (on ? juce::Colour (0xff6ee060) : juce::Colour (0xffe0a030)); g.fillEllipse (510, 880, 18, 18);
        text (g, ! ok ? "No network found" : on ? "Device connected" : "Waiting for device...", 545, 875, 240, 28, 22, cream, juce::Justification::centredLeft);
        if (! on) { g.setColour (juce::Colour (0xbb151311)); g.fillRect (208, 988, 58, 52); }
        text (g, on ? "CONNECTED TO" : "NOT CONNECTED", 297, 987, 220, 26, 22, cream, juce::Justification::centredLeft);
        if (on) text (g, "YOUR STUDIO", 297, 1013, 220, 26, 22, cream, juce::Justification::centredLeft);
        text (g, juce::String::fromUTF8 ("LERDÃO CHECK  v1.0"), 820, 997, 240, 30, 21, cream, juce::Justification::centredRight);
    }
    static juce::Point<int> map (const juce::MouseEvent& e) { return { e.x * 2 + 83, e.y * 2 + 112 }; }
    void setFader (int k, int yy) {
        auto* f = k == 0 ? p.in : p.out;
        float val = yy <= 727 ? (727 - yy) / 102.0f * (k == 0 ? 12.0f : 6.0f) : -(yy - 727) / 138.0f * 60.0f;
        f->setValueNotifyingHost (f->convertTo0to1 (juce::jlimit (-60.0f, k == 0 ? 12.0f : 6.0f, val)));
    }
    void mouseDown (const juce::MouseEvent& e) override {
        auto m = map (e);
        juce::Rectangle<int> faders[] = { { 210, 600, 140, 290 }, { 910, 600, 140, 290 } };
        for (int k = 0; k < 2; ++k)
            if (faders[k].contains (m)) { drag = k; (k == 0 ? p.in : p.out)->beginChangeGesture(); setFader (k, m.y); }
        if (juce::Rectangle<int> (215, 290, 830, 190).contains (m)) {
            if (p.clip[0] || p.clip[1]) { p.clip[0] = false; p.clip[1] = false; }
            else { int h = p.head->get(); *p.head = h == 18 ? 14 : h == 14 ? 9 : 18; }
        }
        if (juce::Rectangle<int> (491, 583, 273, 271).contains (m) && ips.size() > 0) juce::SystemClipboard::copyTextToClipboard (url());
        if (ips.size() > 0 && juce::Rectangle<int> (210, 190, 110, 75).contains (m)) ip = (ip + 1) % ips.size();
    }
    void mouseDrag (const juce::MouseEvent& e) override { if (drag >= 0) setFader (drag, map (e).y); }
    void mouseUp (const juce::MouseEvent&) override { if (drag >= 0) (drag == 0 ? p.in : p.out)->endChangeGesture(); drag = -1; }
    void mouseDoubleClick (const juce::MouseEvent& e) override {
        auto m = map (e);
        if (m.y > 600 && m.y < 890 && m.x < 350) *p.in = 0.0f;
        if (m.y > 600 && m.y < 890 && m.x > 910) *p.out = 0.0f;
    }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override {
        if (map (e).y < 480) *p.head = juce::jlimit (4, 26, p.head->get() + (w.deltaY > 0 ? 1 : -1));
    }
};
juce::AudioProcessorEditor* Proc::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Proc(); }
