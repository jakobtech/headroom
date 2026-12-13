// ---------------------------------------------------------------------------------------------------------------------------
// The loudness equalization of the real FxChain, fed with made-up game sound: quiet footsteps (band-limited noise around
// 1-4 kHz), and volleys of loud shots (a deep thump and broadband noise). It prints how loud the footsteps come out, alone
// and right after a volley, and how loud the shots peak.

#include <random>

namespace test {

constexpr double RATE = 48000.0;
constexpr int SECONDS = 12;
constexpr size_t FRAMES = static_cast<size_t>(RATE) * SECONDS;

struct Event { size_t start, length; };

struct Scene {
    std::vector<float> samples;  // Interleaved stereo.
    std::vector<Event> steps, shots;
};

double Db(double power) { return 10.0 * std::log10(std::max(power, 1e-20)); }

Scene MakeScene() {
    Scene scene;
    scene.samples.assign(FRAMES * 2, 0.0f);
    std::mt19937 random(7);
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
    // A footstep every 350 ms, 70 ms long, around -40 dBFS RMS.
    // Footsteps have little below 1 kHz: a high-pass made from a peak and a low shelf would be overkill, so the
    // cookbook high-pass is written out here (the engine's own may not exist in an older version).
    Biquad high;
    {
        double w0 = 2.0 * 3.14159265358979323846 * 900.0 / RATE, alpha = std::sin(w0) / 1.4, c = std::cos(w0);
        double a0 = 1.0 + alpha;
        high.b0 = high.b2 = static_cast<float>((1.0 + c) / 2.0 / a0);
        high.b1 = static_cast<float>(-(1.0 + c) / a0);
        high.a1 = static_cast<float>(-2.0 * c / a0);
        high.a2 = static_cast<float>((1.0 - alpha) / a0);
    }
    for (size_t at = static_cast<size_t>(0.5 * RATE); at + 4000 < FRAMES; at += static_cast<size_t>(0.35 * RATE)) {
        bool nearShots = false;
        for (double volley : {3.0, 7.0}) {
            if (at > (volley - 0.1) * RATE && at < (volley + 0.65) * RATE) nearShots = true;
        }
        if (nearShots) continue;
        size_t length = static_cast<size_t>(0.07 * RATE);
        for (size_t i = 0; i < length; ++i) {
            float envelope = std::exp(-static_cast<float>(i) / (0.02f * static_cast<float>(RATE)));
            float n = RunBiquad(high, 0, noise(random));
            float value = 0.03f * envelope * n;
            scene.samples[(at + i) * 2] += value;
            scene.samples[(at + i) * 2 + 1] += value * 0.8f;
        }
        scene.steps.push_back({at, length});
    }
    // Two volleys of five shots, 110 ms apart, at 3 s and 7 s: a 60 Hz thump and noise, peaking near full scale.
    for (double volley : {3.0, 7.0}) {
        for (int shot = 0; shot < 5; ++shot) {
            size_t at = static_cast<size_t>((volley + shot * 0.11) * RATE);
            size_t length = static_cast<size_t>(0.09 * RATE);
            for (size_t i = 0; i < length; ++i) {
                float t = static_cast<float>(i) / static_cast<float>(RATE);
                float envelope = std::exp(-t / 0.018f);
                float thump = std::sin(2.0f * 3.14159265f * 60.0f * t) * std::exp(-t / 0.04f);
                float value = 0.55f * envelope * noise(random) + 0.4f * thump;
                scene.samples[(at + i) * 2] += value;
                scene.samples[(at + i) * 2 + 1] += value;
            }
            scene.shots.push_back({at, length});
        }
    }
    // A little background noise, about -66 dBFS.
    for (auto& sample : scene.samples) sample += 0.0007f * noise(random);
    return scene;
}

double EventDb(const std::vector<float>& samples, const Event& event, size_t shift) {
    double sum = 0.0;
    for (size_t i = 0; i < event.length; ++i) {
        size_t at = event.start + shift + i;
        if (at >= FRAMES) break;
        sum += (samples[at * 2] * samples[at * 2] + samples[at * 2 + 1] * samples[at * 2 + 1]) * 0.5;
    }
    return Db(sum / static_cast<double>(event.length));
}

double PeakDb(const std::vector<float>& samples, const Event& event, size_t shift) {
    float peak = 0.0f;
    for (size_t i = 0; i < event.length; ++i) {
        size_t at = event.start + shift + i;
        if (at >= FRAMES) break;
        peak = std::max({peak, std::fabs(samples[at * 2]), std::fabs(samples[at * 2 + 1])});
    }
    return 20.0 * std::log10(std::max(peak, 1e-9f));
}

void Run(const char* label, const LoudnessState& loudness) {
    static const Scene scene = MakeScene();
    std::vector<float> out = scene.samples;
    FxSettings settings;
    settings.loudness = loudness;
    FxChain chain;
    chain.Configure(settings, RATE);
    for (size_t at = 0; at < FRAMES; at += 480) {
        chain.Process(out.data() + at * 2, std::min<size_t>(480, FRAMES - at), true);
    }
    // The look-ahead delays the sound: measure where it comes out.
    size_t shift = loudness.on ? chain.lookahead : 0;
    double calm = 0.0, after = 0.0, calmIn = 0.0;
    int calmCount = 0, afterCount = 0;
    for (const Event& step : scene.steps) {
        double t = step.start / RATE;
        bool afterShots = (t > 3.6 && t < 4.6) || (t > 7.6 && t < 8.6);
        double level = EventDb(out, step, shift);
        if (afterShots) {
            after += level;
            ++afterCount;
        } else {
            calm += level;
            calmIn += EventDb(scene.samples, step, 0);
            ++calmCount;
        }
    }
    double shotPeak = -200.0, shotLevel = 0.0, shotIn = 0.0;
    for (const Event& shot : scene.shots) {
        shotPeak = std::max(shotPeak, PeakDb(out, shot, shift));
        shotLevel += EventDb(out, shot, shift);
        shotIn += EventDb(scene.samples, shot, 0);
    }
    calm /= std::max(1, calmCount);
    after /= std::max(1, afterCount);
    calmIn /= std::max(1, calmCount);
    shotLevel /= static_cast<double>(scene.shots.size());
    shotIn /= static_cast<double>(scene.shots.size());
    printf("%-26s steps %6.1f dB (in %6.1f) | steps after shots %6.1f dB | shots %6.1f dB (in %5.1f), peak %5.1f dBFS"
           " | shots - steps %5.1f dB\n",
           label, calm, calmIn, after, shotLevel, shotIn, shotPeak, shotLevel - calm);
}

// Automatic fire: 20 shots, 90 ms apart, after two seconds of quiet. Prints how loud each shot comes out, so a
// volume that goes down at the start and up again while it goes on shows.
void Volley(const char* label, const LoudnessState& loudness, const EqualizerState& eq) {
    std::mt19937 random(11);
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
    std::vector<float> in(FRAMES * 2, 0.0f);
    std::vector<Event> shots;
    for (int shot = 0; shot < 20; ++shot) {
        size_t at = static_cast<size_t>((2.0 + shot * 0.09) * RATE);
        size_t length = static_cast<size_t>(0.09 * RATE);
        for (size_t i = 0; i < length && at + i < FRAMES; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(RATE);
            float value = 0.55f * std::exp(-t / 0.018f) * noise(random) +
                          0.4f * std::sin(2.0f * 3.14159265f * 60.0f * t) * std::exp(-t / 0.04f);
            in[(at + i) * 2] += value;
            in[(at + i) * 2 + 1] += value;
        }
        shots.push_back({at, length});
    }
    for (auto& sample : in) sample += 0.0007f * noise(random);
    std::vector<float> out = in;
    FxSettings settings;
    settings.loudness = loudness;
    settings.eq = eq;
    FxChain chain;
    chain.Configure(settings, RATE);
    for (size_t at = 0; at < FRAMES; at += 480) {
        chain.Process(out.data() + at * 2, std::min<size_t>(480, FRAMES - at), true);
    }
    size_t shift = loudness.on ? chain.lookahead : 0;
    printf("%-26s each shot, dB:", label);
    for (const Event& shot : shots) printf(" %5.1f", EventDb(out, shot, shift) - EventDb(in, shot, 0));
    printf("\n");
}

}  // namespace test

int main() {
#ifdef HAS_SIMPLE_CUSTOM
    {
        // The settings of the user's game: up 22, down 18, recovery 250 ms, and Basic with bass +7 and treble +6.
        LoudnessState game;
        game.on = true;
        game.release = 4;
        const double values[LOUD_PARAMS] = {8, 3, 250, 18, 22, -20, 2, -60};
        std::copy(values, values + LOUD_PARAMS, game.custom);
        EqualizerState eq;
        eq.on = true;
        eq.bands = 3;
        eq.gains[0] = 70;
        eq.gains[2] = 60;
        test::Volley("Game 22/18/250 + EQ", game, eq);
        test::Volley("Game 22/18/250, no EQ", game, EqualizerState{});
        LoudnessState comp;
        comp.on = true;
        comp.release = 5;
        test::Volley("Comp", comp, EqualizerState{});
    }
#endif
    LoudnessState off;
    test::Run("off", off);
    struct Mode { const char* label; int release; };
    for (Mode mode : {Mode{"Comp", 5}, Mode{"Ultra", 3}, Mode{"Short", 0}, Mode{"Medium", 1}}) {
        LoudnessState state;
        state.on = true;
        state.release = mode.release;
        test::Run(mode.label, state);
    }
    LoudnessState apex;
    apex.on = true;
    apex.release = 4;
    const double values[LOUD_PARAMS] = {12, 6, 250, 16, 16, -15, 4, -30};
    std::copy(values, values + LOUD_PARAMS, apex.custom);
    test::Run("Custom (Apex profile)", apex);
#ifdef HAS_SIMPLE_CUSTOM
    // The three values of the new Custom: quiet sounds up, loud sounds down, recovery.
    struct Simple { const char* label; double up, down, recovery; bool focus; };
    for (Simple simple : {Simple{"Simple 15/18/180", 15, 18, 180, false}, Simple{"Simple 20/24/150", 20, 24, 150, false},
                          Simple{"Simple 15/18/180 + focus", 15, 18, 180, true}}) {
        LoudnessState state;
        state.on = true;
        state.release = 4;
        state.custom[4] = simple.up;
        state.custom[3] = simple.down;
        state.custom[2] = simple.recovery;
        NormalizeLoudCustom(state.custom);
        state.focus = simple.focus;
        test::Run(simple.label, state);
    }
    LoudnessState compFocus;
    compFocus.on = true;
    compFocus.release = 5;
    compFocus.focus = true;
    test::Run("Comp + focus", compFocus);
#endif
    return 0;
}
