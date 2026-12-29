#include <juce_audio_utils/juce_audio_utils.h>
#include "BinaryData.h"
using APVTS = juce::AudioProcessorValueTreeState;

static APVTS::ParameterLayout layout() {
    APVTS::ParameterLayout l;
    auto add = [&](const char* id, float lo, float hi, float def, float step = 0.001f) {
        l.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id, 1}, id,
              juce::NormalisableRange<float>(lo, hi, step), def));
    };
    add("amount",0,1,.6f); add("speed",0,1,.5f); add("human",0,1,.3f); add("nitro",0,1,.2f);
    add("vib",0,1,.1f); add("mix",0,1,1); add("formant",-1,1,0); add("corr",0,1,.6f); add("drift",0,1,0);
    add("oct",-1,1,0,1); add("key",0,11,0,1); add("minor",0,1,0,1); add("chroma",0,1,0,1); add("bypass",0,1,0,1);
    return l;
}

class Proc : public juce::AudioProcessor {
public:
    APVTS state{*this, nullptr, "P", layout()};
    std::atomic<float> level{0}, hz{0};
    Proc() : AudioProcessor(BusesProperties().withInput("In", juce::AudioChannelSet::stereo())
                                             .withOutput("Out", juce::AudioChannelSet::stereo())) {}
    float v(const char* id) { return state.getRawParameterValue(id)->load(); }

    void prepareToPlay(double s, int) override {
        sr = (float) s; win = (int)(sr * 0.033f);
        for (auto& d : delay) d.assign(16384, 0.f);
        input.fill(0); ip = w = 0; phase = 0; ratio = target = 1; t = 0;
        for (auto& f : tone) f.reset();
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& b) const override {
        auto out = b.getMainOutputChannelSet();
        return out == b.getMainInputChannelSet() && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
    }

    void processBlock(juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override {
        juce::ScopedNoDenormals nd;
        const int ch = juce::jmin(2, buf.getNumChannels()), n = buf.getNumSamples();
        const float speed=v("speed"), corr=v("corr"), vib=v("vib"), drift=v("drift"), oct=v("oct"),
                    nitro=v("nitro"), mix=v("mix"), formant=v("formant");
        const bool bypass = v("bypass") > .5f;
        const float ms = 2 + (1-speed)*150 + (1-corr)*100;
        const float glide = 1 - std::exp(-1.f / (ms*sr/1000));
        const float k = 1 + nitro*5;
        level = buf.getRMSLevel(0, 0, n);
        for (int i = 0; i < n; ++i) {
            input[(size_t) ip] = buf.getSample(0, i); ip = (ip+1) % N;
            if (ip % 512 == 0) retarget();
            ratio += (target - ratio) * glide;
            t += 1.f / sr;
            const float cents = std::sin(t*34)*vib*45 + std::sin(t*4.3f)*std::sin(t*1.7f)*drift*40;
            const float r = ratio * std::pow(2.f, oct + cents/1200);
            phase += (1 - r) / (float) win; phase -= std::floor(phase);
            for (int c = 0; c < ch; ++c) {
                auto& d = delay[c];
                const float dry = buf.getSample(c, i);
                d[(size_t) w] = dry;
                float y = 0;
                for (float ph : { phase, std::fmod(phase + .5f, 1.f) }) {
                    float rp = std::fmod((float) w - ph*win - 2 + 16384, 16384.f);
                    int a = (int) rp; float f = rp - a;
                    float s = std::sin(juce::MathConstants<float>::pi * ph);
                    y += (d[(size_t) a]*(1-f) + d[(size_t)((a+1) % 16384)]*f) * s*s;
                }
                y = y*(1-nitro) + std::tanh(y*k)/std::tanh(k)*.8f*nitro;
                buf.setSample(c, i, bypass ? dry : dry*(1-mix) + y*mix);
            }
            w = (w+1) % 16384;
        }
        if (!bypass && std::abs(formant) > .01f)
            for (int c = 0; c < ch; ++c) {
                tone[c].setCoefficients(juce::IIRCoefficients::makePeakFilter(sr, 1800, .8, juce::Decibels::decibelsToGain(formant*12)));
                tone[c].processSamples(buf.getWritePointer(c), n);
            }
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "AutoTune Turbo"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.05; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& m) override {
        if (auto x = state.copyState().createXml()) copyXmlToBinary(*x, m);
    }
    void setStateInformation(const void* data, int size) override {
        if (auto x = getXmlFromBinary(data, size)) state.replaceState(juce::ValueTree::fromXml(*x));
    }
private:
    static constexpr int N = 4096;
    std::array<float, N> input{};
    std::vector<float> delay[2];
    juce::IIRFilter tone[2];
    float sr = 44100, phase = 0, ratio = 1, target = 1, t = 0;
    int ip = 0, w = 0, win = 1500;

    // YIN hangmagasság-felismerés, felezett mintavétellel
    float detect() {
        const int step = sr > 60000 ? 4 : 2;
        const float dsr = sr / step;
        const int maxLag = juce::jmin(1000, (int)(dsr / 65)), len = 512;
        float s[2048]; const int count = juce::jmin(2048, len + maxLag + 1);
        float e = 0;
        for (int i = 0; i < count; ++i) { s[i] = input[(size_t)((ip - count*step + i*step + 2*N) % N)]; e += s[i]*s[i]; }
        if (e / count < 1e-4f) return 0;
        float d[1001]; d[0] = 1; float sum = 0;
        for (int lag = 1; lag < maxLag; ++lag) {
            float x = 0;
            for (int i = 0; i < len; ++i) { float q = s[i] - s[i+lag]; x += q*q; }
            sum += x; d[lag] = sum > 0 ? x*lag/sum : 1;
        }
        for (int lag = (int)(dsr/1000); lag < maxLag - 1; ++lag)
            if (d[lag] < .15f) {
                while (lag + 2 < maxLag && d[lag+1] < d[lag]) ++lag;
                const float a = d[lag-1], b = d[lag], c = d[lag+1], q = a + c - 2*b;
                return dsr / (lag + (q != 0 ? (a-c)/(2*q) : 0));
            }
        return 0;
    }
    void retarget() {
        const float f = detect(); hz = f;
        if (f <= 0) { target = 1; return; }
        const float m = 69 + 12*std::log2(f/440);
        const int key = (int) v("key");
        const int mask = v("chroma") > .5f ? 0xFFF : v("minor") > .5f ? 0x5AD : 0xAB5;
        float best = m, dist = 99;
        for (int note = (int) m - 3; note < (int) m + 5; ++note)
            if ((mask >> (((note - key) % 12 + 12) % 12)) & 1)
                if (std::abs(note - m) < dist) { dist = std::abs(note - m); best = (float) note; }
        float c = (best - m) * v("amount");
        const float human = v("human");
        if (std::abs(best - m) < human*.35f) c *= 1 - human;
        target = std::pow(2.f, c/12);
    }
};

class Editor : public juce::AudioProcessorEditor, private juce::Timer {
    struct Knob { const char* id; float x, y, r; };
    const Knob knobs[7] = {{"amount",223,243,45},{"speed",195,478,40},{"human",111,640,27},{"nitro",247,640,28},
                           {"vib",1098,638,29},{"mix",1232,638,29},{"oct",1233,493,26}};
    struct Puff { float x, y, vx, vy, r, age, life; };
    Proc& p; juce::Image calm, hot; std::vector<Puff> puffs; juce::Random rnd;
    float heat = 0, meter = 0, startVal = 0, startY = 0; const char* drag = nullptr; int ticks = 0;
public:
    Editor(Proc& pr) : AudioProcessorEditor(pr), p(pr) {
        calm = juce::ImageCache::getFromMemory(BinaryData::calm_jpg, BinaryData::calm_jpgSize);
        hot  = juce::ImageCache::getFromMemory(BinaryData::hot_jpg, BinaryData::hot_jpgSize);
        setResizable(true, true); setResizeLimits(672, 378, 2016, 1134);
        getConstrainer()->setFixedAspectRatio(16.0/9.0);
        setSize(1008, 567); startTimerHz(30);
    }
private:
    float scale() const { return getWidth() / 1344.f; }
    void set(const char* id, float val) {
        auto* q = p.state.getParameter(id);
        q->setValueNotifyingHost(q->convertTo0to1(val));
    }
    void timerCallback() override {
        const float dt = 1.f/30; ++ticks;
        const bool over = p.v("bypass") < .5f && (p.v("amount") > .8f || p.v("speed") > .8f);
        heat = juce::jlimit(0.f, 1.f, heat + (over ? dt/4 : -dt/3));
        meter += (juce::jmin(1.f, p.level.load()*5) - meter) * .3f;
        if (heat > .12f)
            for (auto at : { juce::Point<float>(484,425), {610,455}, {865,395} })
                for (int i = 0; i < 3; ++i)
                    if (rnd.nextFloat() < heat*.6f)
                        puffs.push_back({ at.x + rnd.nextFloat()*50-25, at.y + rnd.nextFloat()*16,
                            (at.x < 650 ? -1 : 1)*(20 + rnd.nextFloat()*80), -20 - rnd.nextFloat()*60,
                            10 + rnd.nextFloat()*14, 0, 1 + rnd.nextFloat() });
        for (auto& s : puffs) { s.age += dt; s.x += s.vx*dt; s.y += s.vy*dt; }
        puffs.erase(std::remove_if(puffs.begin(), puffs.end(), [](const Puff& s) { return s.age >= s.life; }), puffs.end());
        repaint();
    }
    void box(juce::Graphics& g, float x, float y, float w, float h, juce::uint32 col, const juce::String& text = {}) {
        g.setColour(juce::Colour(col)); g.fillRoundedRectangle(x, y, w, h, 5);
        if (text.isNotEmpty()) {
            g.setColour(juce::Colours::white); g.setFont(juce::FontOptions(15.f, juce::Font::bold));
            g.drawText(text, juce::Rectangle<float>(x, y, w, h), juce::Justification::centred);
        }
    }
    void paint(juce::Graphics& g) override {
        g.addTransform(juce::AffineTransform::scale(scale()));
        g.drawImageAt(calm, 0, 0);
        g.setOpacity(juce::jlimit(0.f, 1.f, (heat-.35f)/.65f)); g.drawImageAt(hot, 0, 0); g.setOpacity(1);
        for (auto& s : puffs) {
            const float f = s.age/s.life, r = s.r + f*55, a = (1-f)*.55f*juce::jmin(1.f, f*6);
            g.setGradientFill(juce::ColourGradient(juce::Colour(0xffebeef5).withAlpha(a), s.x, s.y,
                                                   juce::Colour(0x00b4b9c8), s.x + r, s.y, true));
            g.fillEllipse(s.x-r, s.y-r, r*2, r*2);
        }
        for (auto& k : knobs) {
            auto* q = p.state.getParameter(k.id);
            const float a = juce::degreesToRadians(135 + 270*q->getValue());
            g.setColour(juce::Colour(0xffb9c3cf)); g.fillEllipse(k.x-k.r, k.y-k.r, k.r*2, k.r*2);
            g.setColour(juce::Colour(0xffff5a3c));
            g.drawLine(k.x + std::cos(a)*k.r*.3f, k.y + std::sin(a)*k.r*.3f, k.x + std::cos(a)*k.r*.95f, k.y + std::sin(a)*k.r*.95f, 7);
        }
        for (float x : { 52.f, 1262.f })
            for (int i = 0; i < 17; ++i)
                box(g, x, 357.f - i*10, 32, 7, i < meter*17 ? (i > 13 ? 0xffff4b3a : i > 9 ? 0xffffd23a : 0xff48e06a) : 0xff2b323c);
        const char* names[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
        const int notes[] = {0,2,4,5,7,9,11,-1};
        for (int i = 0; i < 8; ++i) {
            const bool on = notes[i] < 0 ? p.v("chroma") > .5f : p.v("chroma") < .5f && (int) p.v("key") == notes[i];
            box(g, 496.f + (i%4)*40, 600.f + (i/4)*42, 32, 32, on ? 0xff1596c4 : 0xff2d3748, notes[i] < 0 ? "#" : names[notes[i]]);
        }
        box(g, 496,686,72,29, p.v("minor") < .5f ? 0xff1596c4 : 0xff2d3748, "MAJOR");
        box(g, 578,686,72,29, p.v("minor") > .5f ? 0xff1596c4 : 0xff2d3748, "MINOR");
        for (auto [id, y] : { std::pair<const char*, float>{"corr",613}, {"drift",693} }) {
            box(g, 692, y-4, 168, 8, 0xff151b26); box(g, 682 + 168*p.v(id), y-14, 20, 28, 0xffaeb8c4);
        }
        box(g, 393,603,30,90, 0xff20262f);
        box(g, 392, 632 - p.v("formant")*32, 32, 32, 0xffd8343c, "H");
        for (int o = 1; o >= -1; --o)
            box(g, 1084, 493.f - o*30, 48, 28, (int) p.v("oct") == o ? 0xff1596c4 : 0xff20262f, o > 0 ? "+1" : juce::String(o));
        if (p.v("bypass") > .5f) box(g, 925,625,60,40, 0xee301515, "KI");
        box(g, 1008,200,84,26, 0xff3b5270, juce::String(names[(int) p.v("key")]) + (p.v("minor") > .5f ? " MIN" : " MAJ"));
        if (heat > .6f && (ticks/8) % 2)
            box(g, 290,385,118,44, 0xffc92a2a, juce::String::fromUTF8("T\xc3\x9aLHAJTVA!"));
    }
    void mouseDown(const juce::MouseEvent& e) override {
        const auto m = e.position / scale(); drag = nullptr; startY = m.y;
        auto in = [&](float x, float y, float w, float h) { return juce::Rectangle<float>(x,y,w,h).contains(m); };
        for (auto& k : knobs) if (m.getDistanceFrom({k.x, k.y}) < k.r + 20) drag = k.id;
        if (in(375,595,70,105)) drag = "formant";
        if (in(682,595,190,36)) drag = "corr";
        if (in(682,675,190,36)) drag = "drift";
        if (drag != nullptr) {
            startVal = p.v(drag); p.state.getParameter(drag)->beginChangeGesture(); mouseDrag(e); return;
        }
        const int notes[] = {0,2,4,5,7,9,11,-1};
        for (int i = 0; i < 8; ++i)
            if (in(496.f + (i%4)*40, 600.f + (i/4)*42, 32, 32)) {
                if (notes[i] < 0) set("chroma", 1 - p.v("chroma"));
                else { set("key", (float) notes[i]); set("chroma", 0); }
            }
        if (in(494,682,76,36)) set("minor", 0);
        if (in(576,682,76,36)) set("minor", 1);
        if (m.getDistanceFrom({955,645}) < 48) set("bypass", 1 - p.v("bypass"));
        if (in(1065,450,85,115)) set("oct", m.y < 490 ? 1.f : m.y > 522 ? -1.f : 0.f);
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if (drag == nullptr) return;
        const auto m = e.position / scale(); const juce::String id(drag);
        auto r = p.state.getParameter(drag)->getNormalisableRange();
        const float val = (id == "corr" || id == "drift") ? (m.x - 692)/168
                        : startVal + (startY - m.y)/150 * (r.end - r.start);
        set(drag, juce::jlimit(r.start, r.end, val));
    }
    void mouseUp(const juce::MouseEvent&) override {
        if (drag != nullptr) p.state.getParameter(drag)->endChangeGesture();
        drag = nullptr;
    }
};

juce::AudioProcessorEditor* Proc::createEditor() { return new Editor(*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Proc(); }
