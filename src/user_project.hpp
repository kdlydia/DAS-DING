// NOLINTBEGIN
#pragma once

#include "MayaFlux/MayaFlux.hpp"
#include "MayaFlux/WorkflowIncludes.hpp"

#include "MayaFlux/Transitive/IO/JSONSerializer.hpp"
#include "MayaFlux/Transitive/Parallel/AsyncGroup.hpp"

#include "Binaural.hpp"
#include "Buzz.hpp"
#include "Glyphs.hpp"
#include "Grains.hpp"
#include "Nonsense.hpp"
#include "OscControl.hpp"
#include "Tendencies.hpp"
#include "OvertoneLadder.hpp"
#include "Takes.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <filesystem>
#include <future>
#include <mutex>

/**
 * @file user_project.hpp
 * @brief Voiced with the overtone picker as one of its operations.
 *
 * OvertoneLadder is registered with Voiced: in "operations", "add operation" lists it under
 * Transformer, and "apply" runs it on the selection, or on the whole active stream, keeping
 * what it sings as a new stream. Anything can be given to it: a take of the trainer, a file,
 * or a new take from the capture window ("+").
 *
 * Nonsense is registered beside it: NKOAPP's idea, the melody and loudness of a take sung
 * through a mouth that wanders between random shapes.
 *
 * At start the trainer's takes (nkoapp/overtone/takes) and the NKOAPP karaoke take are added,
 * and Nonsense answers the karaoke take in each of its three characters. OvertoneLadder runs on
 * the trainer's takes only when k_ladders_at_start is true.
 *
 * Live: say or sing a phrase into the mic and stop; it answers in nonsense with your melody and
 * rhythm, each phrase in the next character (babble, drift, rush). It does not listen while it
 * answers, and a phrase less than 30% pitched is not answered, but use headphones, or Voiced's
 * own playback is heard as phrases too.
 *
 * OSC (OscControl.hpp, data/osc.json) can set any of Nonsense's settings over the character's,
 * from the rings, the cube or any other sender.
 *
 * The buzz (Buzz.hpp) is an electrolarynx-like source for a bone conduction speaker, its pitch
 * and level over OSC. While it sounds, the mic is not listened to.
 *
 * Answers play binaurally (Binaural.hpp), for headphones, placed around the head over OSC.
 *
 * Tendencies.hpp: the hand's habits (a pen, or a ring or cube over OSC) nudge each answer.
 *
 * Glyphs.hpp: each pen stroke snaps to one of seven calligraphy strokes and is sung as a syllable.
 *
 * Grains.hpp: while the pen paints, grains of your last phrase are sprayed round the head.
 *
 * The air pen: pen_x, pen_y (and pen_pressure, if routed) from osc.json routes, a ring's tilt
 * for instance, paint glyphs and grains like the tablet's pen. See AirPen.
 */

void settings()
{
    MayaFlux::Config::get_global_input_config().tablet.enabled = true;
}

namespace overtone {

namespace fs = std::filesystem;
using namespace MayaFlux::Journal;

/** Run OvertoneLadder on the trainer's six takes at start, as the 7 Dec version did. */
inline constexpr bool k_ladders_at_start = false;

/** Answers placed around the head for headphones (left on 0, right on 1); false plays them plainly on both. */
inline constexpr bool k_binaural_answers = true;

/**
 * The air pen's pen-down when nothing is routed to pen_pressure: moving faster than k_air_on
 * (tablet widths a second) starts a stroke, k_air_still seconds slower than k_air_off ends it.
 */
inline constexpr double k_air_on = 0.3;
inline constexpr double k_air_off = 0.15;
inline constexpr double k_air_still = 0.3;

/** The pitch glyphs are sung around, in Hz. */
inline constexpr double k_glyph_f0 = 210.0;

/** Output channels the buzz plays on: both, for a speaker that takes either. */
inline constexpr std::array<uint32_t, 2> k_buzz_channels { 0, 1 };

/** @brief One way of answering: a name and the settings Nonsense sings with. */
struct Character {
    std::string name;
    NonsenseConfig config;
};

/** @brief The three characters, taken in turn. */
inline std::vector<Character> characters()
{
    // As fast as you moved your mouth, anywhere in the library.
    NonsenseConfig babble;
    babble.jump = 0.9;
    // Slow, each shape a neighbour of the last, pressed.
    NonsenseConfig drift;
    drift.rate = 2.5;
    drift.jump = 0.05;
    drift.hold = 0.5;
    drift.glottis = "pressed";
    // An accelerando from 3 to 60 shapes a second, hoarse.
    NonsenseConfig rush;
    rush.rate = 3.0;
    rush.rate_end = 60.0;
    rush.jump = 0.6;
    rush.glottis = "hoarse";
    return { { "babble", babble }, { "drift", drift }, { "rush", rush } };
}

/**
 * @brief Cuts phrases out of the mic on the audio thread, with no lock or allocation there.
 *
 * A phrase starts when the input is 15 dB over the quietest it has been lately and ends
 * after 0.3 s of quiet, at 8 s, or when the session stops listening while it answers. Two
 * buffers take turns: one fills while the other waits to be taken; with both waiting,
 * nothing is recorded. Earshot's own capture is not used: in the 7 Dec nightly its frame side
 * and its audio side touch one map unguarded (BufferPipeline::m_operation_data), which crashed.
 */
class PhraseCatcher final : public Buffers::BufferProcessor {
public:
    PhraseCatcher(size_t most_frames, size_t least_frames, std::shared_ptr<std::atomic<int64_t>> deaf_until)
        : m_most(most_frames)
        , m_least(least_frames)
        , m_deaf(std::move(deaf_until))
    {
        for (auto& slot : m_slots) {
            slot.samples.resize(most_frames);
        }
    }

    void processing_function(const std::shared_ptr<Buffers::Buffer>& buffer) override
    {
        const auto audio = std::dynamic_pointer_cast<Buffers::AudioBuffer>(buffer);
        if (!audio || audio->get_data().empty()) {
            return;
        }
        const auto& data = audio->get_data();
        double energy = 0.0;
        for (const double v : data) {
            energy += v * v;
        }
        const double level = std::sqrt(energy / static_cast<double>(data.size()));
        m_room = std::min(m_room * 1.002, std::max(level, 1e-5));
        const bool deaf = std::chrono::steady_clock::now().time_since_epoch().count() < m_deaf->load(std::memory_order_relaxed);
        const bool loud = !deaf && level > std::max(0.006, m_room * 5.6);

        auto& slot = m_slots[m_filling];
        if (m_length == 0 && (!loud || slot.ready.load(std::memory_order_acquire))) {
            return;
        }
        const size_t n = std::min(data.size(), m_most - m_length);
        std::copy_n(data.begin(), n, slot.samples.begin() + static_cast<std::ptrdiff_t>(m_length));
        m_length += n;
        m_quiet = loud ? 0 : m_quiet + data.size();
        if (deaf || m_quiet >= m_tail || m_length >= m_most) {
            if (m_length > m_quiet + m_least) {
                slot.length = m_length;
                slot.ready.store(true, std::memory_order_release);
                m_filling = 1 - m_filling;
            }
            m_length = 0;
            m_quiet = 0;
        }
    }

    /** @brief A finished phrase, if one waits. Call from one thread only. */
    std::optional<std::vector<double>> take()
    {
        for (auto& slot : m_slots) {
            if (slot.ready.load(std::memory_order_acquire)) {
                std::vector<double> out(slot.samples.begin(), slot.samples.begin() + static_cast<std::ptrdiff_t>(slot.length));
                slot.ready.store(false, std::memory_order_release);
                return out;
            }
        }
        return std::nullopt;
    }

private:
    struct Slot {
        std::vector<double> samples;
        size_t length {};
        std::atomic<bool> ready { false };
    };
    std::array<Slot, 2> m_slots;
    size_t m_most;
    size_t m_least;
    size_t m_tail { static_cast<size_t>(0.3 * 48000) };
    std::shared_ptr<std::atomic<int64_t>> m_deaf;
    size_t m_filling { 0 };
    size_t m_length { 0 };
    size_t m_quiet { 0 };
    double m_room { 1.0 };
};

/** @brief A phrase heard and its answer, made on a worker. */
struct Answer {
    std::vector<double> phrase;
    std::vector<double> sung;
    std::string character;
    NonsenseRecord record;
    /** The settings OSC had set, as text. */
    std::string osc;
    /** How the hand's tendencies nudged the character, as text. */
    std::string tendencies;
};

/** @brief Nonsense in each character in turn. Used by one worker at a time. */
struct Answerer {
    std::vector<Character> cast = characters();
    Nonsense<> op;
    size_t turn = 0;
};

struct Take {
    takes::SavedTake saved;
    std::shared_ptr<Kakshya::DynamicSoundStream> you;
};

struct Session {
    std::shared_ptr<Yantra::Voiced::VoicedWorkflow> voiced;
    std::vector<Take> takes;
    std::shared_ptr<std::atomic<bool>> stop = std::make_shared<std::atomic<bool>>(false);
    Parallel::AsyncGroup<void> work;

    std::shared_ptr<Buffers::AudioBuffer> listener;
    std::shared_ptr<PhraseCatcher> catcher;
    std::shared_ptr<Answerer> answerer = std::make_shared<Answerer>();
    std::shared_ptr<OscControl> osc;
    std::vector<std::shared_ptr<Buffers::AudioBuffer>> buzz;
    std::shared_ptr<std::atomic<bool>> buzzing = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<BinauralEngine> binaural;
    std::shared_ptr<Tendencies> tendencies = std::make_shared<Tendencies>();
    /** Strokes from the tablet and from /glyph/pen, each pen fed by one thread. */
    std::shared_ptr<GlyphPen> tablet_pen = std::make_shared<GlyphPen>();
    std::shared_ptr<GlyphPen> osc_pen = std::make_shared<GlyphPen>();
    std::shared_ptr<GlyphPen> air_pen = std::make_shared<GlyphPen>();
    std::shared_ptr<class AirPen> air;
    /** The glyph voice, made on the worker at the first glyph; one glyph sings at a time. */
    std::shared_ptr<std::unique_ptr<GlyphVoice>> glyph_voice = std::make_shared<std::unique_ptr<GlyphVoice>>();
    std::deque<Glyph> glyphs_waiting;
    std::shared_ptr<GrainCloud> grains;
    std::vector<std::shared_ptr<Buffers::AudioBuffer>> grain_ears;
    bool glyph_singing = false;
    std::mutex glyphs_mutex;
    std::vector<std::vector<double>> glyphs_sung;
    std::chrono::steady_clock::time_point tended = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point pictured = std::chrono::steady_clock::now();
    /** The last answer, played again by /space/replay; at start, the karaoke take's first answer. */
    std::mutex last_mutex;
    std::vector<double> last_answer;
    size_t replays_seen = 0;
    std::vector<std::shared_ptr<Buffers::AudioBuffer>> ears;
    /** Phrases waiting for the worker, and whether it is busy. Frame thread only. */
    std::deque<std::vector<double>> waiting;
    bool answering = false;
    /** Answers made, taken on the frame. */
    std::mutex answers_mutex;
    std::vector<Answer> finished;
    /** Steady-clock nanoseconds until which the mic is not listened to, while an answer sounds. */
    std::shared_ptr<std::atomic<int64_t>> deaf_until = std::make_shared<std::atomic<int64_t>>(0);
    /** The last few answers' samplers, kept while they sound. */
    std::deque<std::shared_ptr<Kriya::SamplingPipeline>> playing;
    std::atomic<size_t> answers { 0 };

    /**
     * Streams to add to Voiced, taken on the frame. Adding from another thread records GPU
     * commands beside the frame's, which the installed nightly does not allow for (it
     * crashed in ShaderFoundry::release_command).
     */
    std::mutex pending_mutex;
    std::vector<std::pair<std::shared_ptr<Kakshya::DynamicSoundStream>, std::string>> pending;

    void post(std::shared_ptr<Kakshya::DynamicSoundStream> stream, std::string name)
    {
        const std::scoped_lock lock(pending_mutex);
        pending.emplace_back(std::move(stream), std::move(name));
    }

    /** @brief Add what was posted. Call on the frame. */
    void add_posted()
    {
        decltype(pending) taken;
        {
            const std::scoped_lock lock(pending_mutex);
            taken.swap(pending);
        }
        for (auto& [stream, name] : taken) {
            voiced->add(stream, name);
        }
    }

    /** Ends the runs after the one under way; work then waits for it. */
    ~Session() { stop->store(true); }
};

/** @brief Every take folder with a result.json and a you.wav, oldest first. */
inline std::vector<Take> read_takes(const fs::path& folder)
{
    std::vector<fs::path> dirs;
    if (fs::is_directory(folder)) {
        for (const auto& entry : fs::directory_iterator(folder)) {
            if (fs::exists(entry.path() / "result.json") && fs::exists(entry.path() / "you.wav")) {
                dirs.push_back(entry.path());
            }
        }
    }
    std::ranges::sort(dirs);

    std::vector<Take> out;
    IO::JSONSerializer json;
    for (const auto& dir : dirs) {
        auto saved = json.read<takes::SavedTake>((dir / "result.json").string());
        if (!saved) {
            MF_WARN(Component::USER, Context::FileIO, "Skipping {}: {}", dir.string(), json.last_error());
            continue;
        }
        auto you = get_io_manager()->load_audio_bounded((dir / "you.wav").string(), Config::get_sample_rate() * 30, true);
        if (!you) {
            MF_WARN(Component::USER, Context::FileIO, "Skipping {}: you.wav did not load", dir.string());
            continue;
        }
        out.push_back(Take { .saved = std::move(*saved), .you = std::move(you) });
    }
    return out;
}

/** @brief One channel of samples as a stream at the engine's rate. */
inline std::shared_ptr<Kakshya::DynamicSoundStream> to_stream(const std::vector<double>& samples)
{
    auto stream = std::make_shared<Kakshya::DynamicSoundStream>(Config::get_sample_rate(), 1);
    stream->ensure_capacity(samples.size());
    stream->write_frames(std::span<const double>(samples), 0, 0);
    return stream;
}

/** @brief Run OvertoneLadder on channel 0 of a stream, as Voiced's apply gives it. */
inline std::pair<std::vector<double>, OvertoneLadderRecord> run(OvertoneLadder<>& op,
    const std::shared_ptr<Kakshya::DynamicSoundStream>& stream)
{
    // Copied out as Voiced copies a source's channel: a loaded file is stored row-major,
    // where a span of one channel cannot be handed out.
    std::vector<double> heard(stream->get_num_frames(), 0.0);
    stream->get_channel_frames(std::span<double>(heard), 0, 0);
    Yantra::DataIO input { std::vector<Kakshya::DataVariant> { std::move(heard) },
        std::shared_ptr<Kakshya::SignalSourceContainer>(stream) };
    auto answer = op.apply_operation(input);
    if (answer.data.empty()) {
        throw std::runtime_error("OvertoneLadder answered nothing");
    }
    const auto sung = Kakshya::convert_variant<double>(answer.data.front());
    return { std::vector<double>(sung.begin(), sung.end()), op.last_record() };
}

/** @brief Side by side: what the trainer found for a take (Python, Praat) and what OvertoneLadder found. */
inline void report(const takes::SavedTake& saved, const OvertoneLadderRecord& r)
{
    std::string steps;
    for (size_t i = 0; i < r.harmonics.size(); ++i) {
        const auto old = std::ranges::find(saved.steps, r.harmonics[i], &takes::SavedStep::n);
        steps += std::format(" h{}:{:.0f}/{:.0f}", r.harmonics[i], old != saved.steps.end() ? old->rendered : NAN, r.heard_db[i]);
    }
    MF_PRINT("take {}  f0 {:.1f} / {:.1f} Hz  F1-3 {:.0f} {:.0f} {:.0f} / {:.0f} {:.0f} {:.0f}  vowel {} / {}  towards h{} / h{}  ({:.1f} s)",
        saved.id, saved.f0, r.f0,
        saved.formants.size() > 2 ? saved.formants[0] : NAN, saved.formants.size() > 2 ? saved.formants[1] : NAN,
        saved.formants.size() > 2 ? saved.formants[2] : NAN, r.formants[0], r.formants[1], r.formants[2],
        saved.vowel, r.vowel, saved.n0, r.towards, r.seconds);
    MF_PRINT("    lift dB, trainer / here:{}", steps);
}

/** @brief Run any operation on channel 0 of a stream, as Voiced's apply gives it, and return channel 0 of the answer. */
template <typename Op>
inline std::vector<double> sing(Op& op, const std::shared_ptr<Kakshya::DynamicSoundStream>& stream)
{
    std::vector<double> heard(stream->get_num_frames(), 0.0);
    stream->get_channel_frames(std::span<double>(heard), 0, 0);
    Yantra::DataIO input { std::vector<Kakshya::DataVariant> { std::move(heard) },
        std::shared_ptr<Kakshya::SignalSourceContainer>(stream) };
    auto answer = op.apply_operation(input);
    if (answer.data.empty()) {
        throw std::runtime_error("the operation answered nothing");
    }
    const auto out = Kakshya::convert_variant<double>(answer.data.front());
    return { out.begin(), out.end() };
}

/** @brief The first @p n words of a spelled answer. */
inline std::string first_words(const std::string& spelled, size_t n)
{
    std::string out;
    size_t words = 0;
    for (char c : spelled) {
        if (c == ' ' && ++words >= n) {
            return out + " …";
        }
        out += c;
    }
    return out;
}

inline void print_answer(const std::string& what, const std::string& character, const NonsenseRecord& r)
{
    MF_PRINT("{} → {}: {:.1f} syllables/s heard, {} shapes at {:.0f}→{:.0f}/s, median {:.0f} Hz, \"{}\" ({:.1f} s)",
        what, character, r.syllables_per_second, r.targets, r.rate_start, r.rate_end, r.median_f0,
        first_words(r.spelled, 16), r.seconds);
}

/** @brief Nonsense answers the NKOAPP karaoke take in each character, one after another. */
inline void answer_karaoke(std::weak_ptr<Session> weak, std::shared_ptr<Kakshya::DynamicSoundStream> karaoke,
    std::shared_ptr<std::atomic<bool>> stop)
{
    Nonsense<> op;
    for (const auto& who : characters()) {
        if (stop->load()) {
            return;
        }
        try {
            op.set_config(who.config);
            auto sung = sing(op, karaoke);
            print_answer("karaoke", who.name, op.last_record());
            if (auto session = weak.lock(); session && !stop->load()) {
                {
                    const std::scoped_lock lock(session->last_mutex);
                    if (session->last_answer.empty()) {
                        session->last_answer = sung;
                    }
                }
                session->post(to_stream(sung),
                    std::format("karaoke · {} · {}", who.name, first_words(op.last_record().spelled, 6)));
            }
        } catch (const std::exception& e) {
            MF_ERROR(Component::USER, Context::Worker, "Nonsense ({}) on the karaoke take: {}", who.name, e.what());
        }
    }
}

/** @brief Play an answer, binaurally or on both outputs, and stop listening until it has sounded. */
inline void play(Session& session, const std::vector<double>& samples)
{
    if (!session.binaural || !session.binaural->play(samples)) {
        auto stream = to_stream(samples);
        for (uint32_t channel = 0; channel < 2; ++channel) {
            auto voice = create_sampler_from_stream(stream, channel);
            voice->play(0, voice->slice_from_stream());
            session.playing.push_back(voice);
        }
        while (session.playing.size() > 8) {
            session.playing.pop_front();
        }
    }
    const auto sounds = std::chrono::duration<double>(static_cast<double>(samples.size()) / Config::get_sample_rate() + 0.4);
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::nanoseconds>(sounds);
    session.deaf_until->store(until.time_since_epoch().count());
}

/**
 * @brief Answer one phrase on a worker, in the next character, nudged by the hand's tendencies,
 * with what OSC has set outright over both.
 */
inline Answer answer_phrase(Answerer& answerer, const Tendencies* tendencies, const OscControl* osc, std::vector<double> phrase)
{
    Answer out;
    const auto& who = answerer.cast[answerer.turn % answerer.cast.size()];
    auto config = who.config;
    config.min_pitched = 0.3;
    if (tendencies) {
        out.tendencies = tendencies->apply(config);
    }
    if (osc) {
        out.osc = osc->apply(config);
    }
    answerer.op.set_config(config);
    out.sung = sing(answerer.op, to_stream(phrase));
    out.record = answerer.op.last_record();
    out.character = who.name;
    if (!out.sung.empty()) {
        ++answerer.turn;
    }
    out.phrase = std::move(phrase);
    return out;
}

/** @brief On the frame: take phrases from the catcher, start the worker, play and keep what it made. */
inline void tend(const std::shared_ptr<Session>& s)
{
    while (auto phrase = s->catcher->take()) {
        if (s->waiting.size() < 3) {
            s->waiting.push_back(std::move(*phrase));
        }
    }

    std::vector<Answer> done;
    {
        const std::scoped_lock lock(s->answers_mutex);
        done.swap(s->finished);
    }
    for (auto& a : done) {
        s->answering = false;
        if (a.sung.empty()) {
            MF_PRINT("not answered: {:.1f} s, {:.0f}% pitched", static_cast<double>(a.phrase.size()) / Config::get_sample_rate(),
                100.0 * a.record.pitched_share);
            continue;
        }
        const size_t n = ++s->answers;
        print_answer(std::format("phrase {} ({:.1f} s)", n, static_cast<double>(a.phrase.size()) / Config::get_sample_rate()),
            a.character, a.record);
        if (!a.tendencies.empty()) {
            MF_PRINT("    tendencies:{}", a.tendencies);
        }
        if (!a.osc.empty()) {
            MF_PRINT("    OSC:{}", a.osc);
        }
        play(*s, a.sung);
        {
            const std::scoped_lock lock(s->last_mutex);
            s->last_answer = a.sung;
        }
        if (s->grains) {
            s->grains->set_material(a.phrase);
            MF_PRINT("    grains now come from phrase {}", n);
        }
        s->voiced->add(to_stream(a.phrase), std::format("phrase {} · you", n));
        s->voiced->add(to_stream(a.sung), std::format("phrase {} · {} · {}", n, a.character, first_words(a.record.spelled, 6)));
    }

    if (!s->answering && !s->waiting.empty()) {
        s->answering = true;
        auto phrase = std::move(s->waiting.front());
        s->waiting.pop_front();
        s->work.submit(std::async(std::launch::async,
            [weak = std::weak_ptr<Session>(s), answerer = s->answerer, tendencies = s->tendencies, osc = s->osc,
                phrase = std::move(phrase)]() mutable {
                Answer a;
                try {
                    a = answer_phrase(*answerer, tendencies.get(), osc.get(), std::move(phrase));
                } catch (const std::exception& e) {
                    MF_ERROR(Component::USER, Context::Worker, "Nonsense on a phrase: {}", e.what());
                }
                if (auto session = weak.lock()) {
                    const std::scoped_lock lock(session->answers_mutex);
                    session->finished.push_back(std::move(a));
                }
            }));
    }
}

/**
 * @brief Listen on input channel 0: each phrase, once you stop, is answered by Nonsense.
 *
 * PhraseCatcher cuts the phrases on the audio thread. tend(), on the frame, hands them to one
 * worker at a time, and plays and keeps each answer with the phrase it answers. A phrase less
 * than 30% pitched (a noise, a cough, the room) is not answered.
 */
inline void listen(const std::shared_ptr<Session>& session)
{
    const auto rate = static_cast<double>(Config::get_sample_rate());
    session->listener = create_input_listener_buffer(0, false);
    session->catcher = std::make_shared<PhraseCatcher>(static_cast<size_t>(8.0 * rate), static_cast<size_t>(0.35 * rate),
        session->deaf_until);
    add_processor(session->catcher, session->listener, Buffers::ProcessingToken::AUDIO_BACKEND);
    MF_PRINT("Listening: say or sing a phrase, then stop. Use headphones.");
}

/**
 * @brief The buzz on k_buzz_channels, one buffer each, silent until /buzz/level is sent.
 *
 * The processor is set before the buffer is registered, so the audio thread never sees the swap.
 */
inline void start_buzz(const std::shared_ptr<Session>& session)
{
    for (const uint32_t channel : k_buzz_channels) {
        auto buffer = std::make_shared<Buffers::AudioBuffer>(channel, Config::get_buffer_size());
        buffer->set_default_processor(std::make_shared<BuzzProcessor>(session->osc, session->buzzing,
            static_cast<double>(Config::get_sample_rate())));
        register_audio_buffer(buffer, channel);
        session->buzz.push_back(std::move(buffer));
    }
}

/** @brief The binaural engine and one buffer per ear, its processor set before the buffer is registered. */
inline void start_binaural(const std::shared_ptr<Session>& session)
{
    try {
        const auto rate = static_cast<double>(Config::get_sample_rate());
        session->binaural = std::make_shared<BinauralEngine>(fs::path(MAYAFLUX_PROJECT_ROOT) / "data" / "hrtf", session->osc,
            session->tendencies, rate,
            Config::get_buffer_size(), static_cast<size_t>(10.0 * rate));
    } catch (const std::exception& e) {
        MF_WARN(Component::USER, Context::FileIO, "No binaural answers: {}", e.what());
        return;
    }
    for (uint32_t ear = 0; ear < 2; ++ear) {
        auto buffer = std::make_shared<Buffers::AudioBuffer>(ear, Config::get_buffer_size());
        buffer->set_default_processor(std::make_shared<BinauralEar>(session->binaural, ear));
        register_audio_buffer(buffer, ear);
        session->ears.push_back(std::move(buffer));
    }
}

/**
 * @brief The first tablet's pen feeds Tendencies. With no tablet, the hand comes over OSC only.
 *
 * The node is kept for the life of the program, as the tunnel piece keeps its tablet.
 */
inline void start_pen(const std::shared_ptr<Session>& session)
{
    static auto& tablet = *new std::shared_ptr<Nodes::Input::TabletNode>(
        vega.read_tablet(Nodes::Input::TabletConfig::position_x(), Core::InputBinding::tablet(0)));
    if (!tablet) {
        MF_PRINT("No tablet: the hand comes from /hand/x and /hand/y.");
        return;
    }
    tablet->on_frame([tendencies = session->tendencies, pen = session->tablet_pen](Nodes::Input::TabletContext& ctx) {
        const double x = ctx.frame[Core::TabletFrame::X];
        const double y = ctx.frame[Core::TabletFrame::Y];
        tendencies->pen(x, y, ctx.in_proximity());
        pen->frame(x, y, ctx.frame[Core::TabletFrame::PRESSURE], ctx.in_contact());
    });
    MF_PRINT("Pen: when a tablet is near, the pen's habits nudge the answers; otherwise /hand/x and /hand/y do.");
}

/**
 * @brief A pen in the air, from pen_x and pen_y (routed from a ring's tilt, or sent as /pen/x
 * and /pen/y). With pen_pressure routed, it is the pen-down; without, moving draws and holding
 * still lifts the pen. Runs on the frame, so it is the only thread feeding Session::air_pen.
 */
class AirPen {
public:
    void update(const OscControl& osc, double dt, GlyphPen& pen)
    {
        const double x = osc.value(OscControl::index_of("pen_x"));
        const double y = osc.value(OscControl::index_of("pen_y"));
        if (std::isnan(x) || std::isnan(y) || dt <= 0.0) {
            return;
        }
        // Two smoothings, 0.1 s and 0.3 s: the pen follows the fast one, and the gap between
        // them is the speed. A ring's tilt jitters, and jitter moves neither far, so it never
        // reads as drawing, where speed from one tick to the next would.
        if (std::isnan(m_x)) {
            m_x = m_slow_x = x;
            m_y = m_slow_y = y;
        }
        const double fast = 1.0 - std::exp(-dt / 0.1);
        const double slow = 1.0 - std::exp(-dt / 0.3);
        m_x += (std::clamp(x, 0.0, 1.0) - m_x) * fast;
        m_y += (std::clamp(y, 0.0, 1.0) - m_y) * fast;
        m_slow_x += (std::clamp(x, 0.0, 1.0) - m_slow_x) * slow;
        m_slow_y += (std::clamp(y, 0.0, 1.0) - m_slow_y) * slow;
        const double speed = std::hypot((m_x - m_slow_x) * k_tablet_aspect, m_y - m_slow_y) / 0.2;

        const double pressure = osc.value(OscControl::index_of("pen_pressure"));
        if (!std::isnan(pressure)) {
            m_down = pressure > 0.05;
            pen.frame(m_x, m_y, std::clamp(pressure, 0.0, 1.0), m_down);
            return;
        }
        if (!m_down && speed > k_air_on) {
            m_down = true;
            m_still = 0.0;
        } else if (m_down) {
            m_still = speed < k_air_off ? m_still + dt : 0.0;
            if (m_still >= k_air_still) {
                m_down = false;
            }
        }
        // Faster is louder, as pressure would be.
        pen.frame(m_x, m_y, 0.4 + 0.6 * std::clamp(speed / 1.5, 0.0, 1.0), m_down);
    }

private:
    double m_x { NAN };
    double m_y { NAN };
    double m_slow_x { NAN };
    double m_slow_y { NAN };
    double m_still { 0.0 };
    bool m_down { false };
};

/** @brief The grain spray and one buffer per ear, its processor set before the buffer is registered. */
inline void start_grains(const std::shared_ptr<Session>& session)
{
    try {
        session->grains = std::make_shared<GrainCloud>(fs::path(MAYAFLUX_PROJECT_ROOT) / "data" / "hrtf",
            std::vector<std::shared_ptr<const GlyphPen>> { session->tablet_pen, session->osc_pen, session->air_pen }, session->tendencies,
            session->osc,
            static_cast<double>(Config::get_sample_rate()), Config::get_buffer_size());
    } catch (const std::exception& e) {
        MF_WARN(Component::USER, Context::FileIO, "No grains: {}", e.what());
        return;
    }
    for (uint32_t ear = 0; ear < 2; ++ear) {
        auto buffer = std::make_shared<Buffers::AudioBuffer>(ear, Config::get_buffer_size());
        buffer->set_default_processor(std::make_shared<StereoEar<GrainCloud>>(session->grains, ear));
        register_audio_buffer(buffer, ear);
        session->grain_ears.push_back(std::move(buffer));
    }
}

/** @brief On the frame: snap finished strokes to glyphs, sing one at a time on a worker, play what was sung. */
inline void paint(const std::shared_ptr<Session>& s)
{
    for (const auto& pen : { s->tablet_pen, s->osc_pen, s->air_pen }) {
        while (auto stroke = pen->take()) {
            auto glyph = classify(*stroke);
            MF_PRINT("glyph {} {} · {:.2f} s · pressure {:.2f}", glyph.mark, glyph.name, glyph.seconds, glyph.pressure);
            if (s->glyphs_waiting.size() < 4) {
                s->glyphs_waiting.push_back(std::move(glyph));
            }
        }
    }
    std::vector<std::vector<double>> sung;
    {
        const std::scoped_lock lock(s->glyphs_mutex);
        sung.swap(s->glyphs_sung);
    }
    for (const auto& samples : sung) {
        s->glyph_singing = false;
        if (!samples.empty()) {
            play(*s, samples);
        }
    }
    if (!s->glyph_singing && !s->glyphs_waiting.empty()) {
        s->glyph_singing = true;
        auto glyph = std::move(s->glyphs_waiting.front());
        s->glyphs_waiting.pop_front();
        s->work.submit(std::async(std::launch::async, [weak = std::weak_ptr<Session>(s), voice = s->glyph_voice, glyph = std::move(glyph)] {
            std::vector<double> out;
            try {
                if (!*voice) {
                    *voice = std::make_unique<GlyphVoice>(NonsenseConfig {}.library, VTL_SPEAKER);
                }
                out = (*voice)->sing(glyph, static_cast<double>(Config::get_sample_rate()), k_glyph_f0);
                MF_PRINT("    sung {} {}", glyph.mark, (*voice)->spelled(glyph));
            } catch (const std::exception& e) {
                MF_ERROR(Component::USER, Context::Worker, "Glyph {}: {}", glyph.name, e.what());
            }
            if (auto session = weak.lock()) {
                const std::scoped_lock lock(session->glyphs_mutex);
                session->glyphs_sung.push_back(std::move(out));
            }
        }));
    }
}

inline void run_all(std::weak_ptr<Session> weak, std::vector<Take> takes, std::shared_ptr<std::atomic<bool>> stop)
{
    OvertoneLadder<> op;
    for (const auto& take : takes) {
        if (stop->load()) {
            return;
        }
        try {
            auto [sung, record] = run(op, take.you);
            report(take.saved, record);
            const auto name = std::format("\"{}\" {} · OvertoneLadder", record.vowel, takes::note_name(record.f0));
            if (stop->load()) {
                return;
            }
            if (auto session = weak.lock()) {
                session->post(to_stream(sung), name);
            }
        } catch (const std::exception& e) {
            MF_ERROR(Component::USER, Context::Worker, "OvertoneLadder on take {}: {}", take.saved.id, e.what());
        }
    }
    MF_PRINT("OvertoneLadder ran on all {} takes", takes.size());
}

} // namespace overtone

/**
 * @brief Open Voiced with OvertoneLadder among its operations, add the takes, run it on them.
 *
 * The view is made on a FRAME_ACCURATE task, since windows belong to the graphics frame.
 * Answers made on other threads are posted and added on the frame (Session::add_posted).
 */
void compose()
{
    using namespace overtone;

    auto session = store(std::make_shared<Session>());
    session->takes = read_takes(VTL_TAKES);
    MF_PRINT("{} takes from {}", session->takes.size(), VTL_TAKES);

    schedule_sequence({ { 0.05, [session] {
                             try {
                                 auto registry = std::make_shared<Yantra::OperationRegistry>(Yantra::make_default_registry());
                                 const std::string library = OvertoneLadderConfig {}.library;
                                 registry->add<OvertoneLadder<>>(50,
                                     { library + "/params.npy", library + "/tf.npy", library + "/df.npy", VTL_SPEAKER });
                                 registry->add<Nonsense<>>(50,
                                     { library + "/params.npy", library + "/tf.npy", library + "/df.npy", VTL_SPEAKER });

                                 Yantra::Voiced::VoicedOptions options;
                                 options.title = "Overtones and nonsense · VocalTractLab";
                                 options.pitch_weights = std::string(MAYAFLUX_PROJECT_ROOT) + "/data/tensors/swiftf0/weights.pt";
                                 options.operations = registry;
                                 options.io = get_io_manager();
                                 session->voiced = std::make_shared<Yantra::Voiced::VoicedWorkflow>(
                                     get_scheduler(), get_buffer_manager(), options);
                                 session->voiced->show();
                                 schedule_metro(0.05, [weak = std::weak_ptr<Session>(session)] {
                                     if (auto s = weak.lock(); s && s->voiced) {
                                         s->add_posted();
                                         if (s->osc) {
                                             s->osc->tick();
                                         }
                                         if (s->osc) {
                                             const auto now = std::chrono::steady_clock::now();
                                             const double dt = std::chrono::duration<double>(now - s->tended).count();
                                             s->tendencies->update(*s->osc, dt);
                                             if (s->air) {
                                                 s->air->update(*s->osc, dt, *s->air_pen);
                                             }
                                             s->tended = now;
                                             if (now - s->pictured >= std::chrono::seconds(5)) {
                                                 s->pictured = now;
                                                 if (const auto picture = s->tendencies->picture(); !picture.empty()) {
                                                     MF_PRINT("{}", picture);
                                                 }
                                             }
                                         }
                                         paint(s);
                                         if (s->osc && s->osc->replays() != s->replays_seen) {
                                             s->replays_seen = s->osc->replays();
                                             const std::scoped_lock lock(s->last_mutex);
                                             if (!s->last_answer.empty()) {
                                                 play(*s, s->last_answer);
                                             }
                                         }
                                         if (s->buzzing->load(std::memory_order_relaxed) || (s->grains && s->grains->sounding())) {
                                             const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
                                             s->deaf_until->store(until.time_since_epoch().count());
                                         }
                                         if (s->catcher) {
                                             tend(s);
                                         }
                                     }
                                 }, "voiced_adds", Vruta::ProcessingToken::FRAME_ACCURATE);

                                 for (const auto& take : session->takes) {
                                     session->voiced->add(take.you, std::format("\"{}\" {} · you", take.saved.vowel, take.saved.note));
                                 }

                                 const auto karaoke_path = fs::path(VTL_TAKES).parent_path().parent_path() / "audio" / "karaoke2.wav";
                                 auto karaoke = get_io_manager()->load_audio_bounded(karaoke_path.string(), Config::get_sample_rate() * 30, true);
                                 if (karaoke) {
                                     session->voiced->add(karaoke, "karaoke · you");
                                     if (session->grains) {
                                         std::vector<double> voice(karaoke->get_num_frames(), 0.0);
                                         karaoke->get_channel_frames(std::span<double>(voice), 0, 0);
                                         session->grains->set_material(std::move(voice));
                                     }
                                 } else {
                                     MF_WARN(Component::USER, Context::FileIO, "{} did not load", karaoke_path.string());
                                 }

                                 session->work.submit(std::async(std::launch::async,
                                     [weak = std::weak_ptr<Session>(session), takes = session->takes, karaoke, stop = session->stop] {
                                         if (karaoke) {
                                             answer_karaoke(weak, karaoke, stop);
                                         }
                                         if (k_ladders_at_start) {
                                             run_all(weak, takes, stop);
                                         }
                                     }));
                             } catch (const std::exception& e) {
                                 MF_ERROR(Component::USER, Context::Runtime, "Voiced could not open: {}", e.what());
                             }
                         } } },
        "voiced_view", Vruta::ProcessingToken::FRAME_ACCURATE);

    session->osc = std::make_shared<OscControl>(fs::path(MAYAFLUX_PROJECT_ROOT) / "data" / "osc.json", session->osc_pen);
    start_buzz(session);
    if (k_binaural_answers) {
        start_binaural(session);
    }
    start_grains(session);
    session->air = std::make_shared<AirPen>();
    start_pen(session);
    listen(session);
}
// NOLINTEND
