// NOLINTBEGIN
#pragma once

#include "MayaFlux/MayaFlux.hpp"
#include "MayaFlux/Portal/Network/MessageUtils.hpp"
#include "MayaFlux/Transitive/IO/JSONSerializer.hpp"
#include "MayaFlux/Transitive/Memory/SnapshotCell.hpp"

#include "Glyphs.hpp"
#include "Nonsense.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>

/**
 * @file OscControl.hpp
 * @brief Nonsense's settings steered over OSC: by the rings, the cube, or anything that sends it.
 *
 * OSC is listened for on one UDP port (9000 unless osc.json says otherwise), from this machine
 * or any other on the network. /nonsense/<setting> takes a value in the setting's own units.
 * Any other address can be routed onto a setting in osc.json, with a range to map; the file is
 * read again when it is saved. Once a setting has had a value it overrides the character's,
 * until /nonsense/release (all, or the one named), or the route that set it is taken out of
 * osc.json.
 *
 * Every five seconds the addresses heard are printed, with how often and their last arguments,
 * so a new sender's addresses can be read off and routed.
 *
 * The values are read when an answer is begun: it takes the hand as it is when the phrase ends.
 */

namespace overtone {

/** @brief One OSC argument mapped onto one setting: in_lo..in_hi becomes out_lo..out_hi, clamped. */
struct OscRoute {
    std::string address;
    uint32_t arg {};
    std::string setting;
    double in_lo { 0.0 };
    double in_hi { 1.0 };
    double out_lo { 0.0 };
    double out_hi { 1.0 };
};
MF_DESCRIBE(OscRoute)

/** @brief osc.json: the port, read at start only, and the routes. */
struct OscFile {
    uint32_t port { 9000 };
    std::vector<OscRoute> routes;
};
MF_DESCRIBE(OscFile)

class OscControl {
public:
    /**
     * Nonsense's settings, in their own units (shapes a second, 0..1, semitones, VTL lung
     * pressure, an index), then the buzz's (Hz, 0..1, seconds), sent as /buzz/pitch and so on,
     * then where answers sound around the head (degrees), sent as /space/azimuth and so on,
     * then where the hand is (0..1), sent as /hand/x and /hand/y, which Tendencies reads,
     * then the grain spray's level (0 off), sent as /grains/level,
     * then a pen in the air (0..1, y down; pressure optional), sent as /pen/x and so on or routed
     * from a ring: the air pen paints glyphs and grains with it,
     * then the live tract (0..1 each; level 0 is silent; pitch in Hz), sent as /tract/tongue and so on,
     * then a narrowing of the tract (place 0 throat .. 1 lips, narrow 0 open .. 1 closed), sent as
     * /tract/place and /tract/narrow,
     * then the tune on the buzz (touch 1 down, 0 up; bend in semitones, -1..1), sent as /tune/touch and /tune/bend.
     */
    static constexpr std::array<std::string_view, 27> k_settings { "rate", "rate_end", "jump", "hold", "pitch", "pressure", "glottis",
        "buzz_pitch", "buzz_level", "buzz_glide", "space_azimuth", "space_elevation", "hand_x", "hand_y", "grains_level",
        "pen_x", "pen_y", "pen_pressure", "tract_tongue", "tract_open", "tract_lips", "tract_level", "tract_pitch",
        "tract_place", "tract_narrow", "tune_touch", "tune_bend" };
    /** A touch shorter than this is a tap (taps()), as the air pen's are. */
    static constexpr double k_tap_seconds = 0.35;
    /** Glottis shapes by index, pressed to whispered, then the two hoarse ones. Names are taken too. */
    static constexpr std::array<std::string_view, 6> k_glottis { "pressed", "modal", "breathy", "whisper", "hoarse", "hoarse2" };

    static constexpr size_t index_of(std::string_view setting)
    {
        return static_cast<size_t>(std::ranges::find(k_settings, setting) - k_settings.begin());
    }

    /**
     * @brief The largest shake heard since the last call, and forget it: for any address ending in /acc
     *        with x y z in g, how far the reading's size is from 1 g, the size of gravity at rest.
     */
    [[nodiscard]] double take_jolt() { return m_state->jolt.exchange(0.0, std::memory_order_relaxed); }

    /** @brief How many /space/replay messages have come. */
    [[nodiscard]] size_t replays() const { return m_state->replays.load(std::memory_order_relaxed); }

    /** @brief A setting's last value, NaN if it has none. Safe from any thread, the audio one too. */
    [[nodiscard]] double value(size_t index) const { return m_state->values[index].load(std::memory_order_relaxed); }

    /**
     * @brief Taps of a setting so far: times it went above 0.5 (a touch) and back within
     *        k_tap_seconds, timed as the messages arrive, so a stalled frame does not miss one. Any thread.
     */
    [[nodiscard]] uint32_t taps(size_t index) const { return m_state->taps[index].load(std::memory_order_relaxed); }

    /** @brief Seconds a setting has been above 0.5 (a touch held), 0 when it is not. Any thread. */
    [[nodiscard]] double held_for(size_t index) const
    {
        const int64_t at = m_state->pressed_at[index].load(std::memory_order_relaxed);
        if (!(value(index) > 0.5) || at == 0) {
            return 0.0;
        }
        return static_cast<double>(std::chrono::steady_clock::now().time_since_epoch().count() - at) * 1e-9;
    }

    /** @brief Give a setting a value from inside the program, as a message would. Any thread. */
    void put(size_t index, double value) { m_state->values[index].store(value, std::memory_order_relaxed); }

    /** @param pen Fed by /glyph/pen x y pressure (pressure 0 lifts it), if given. */
    explicit OscControl(std::filesystem::path file, std::shared_ptr<GlyphPen> pen = nullptr)
        : m_file(std::move(file))
    {
        m_state->pen = std::move(pen);
        const auto loaded = read();
        if (loaded) {
            m_state->routes.publish(loaded->routes);
        }
        const auto port = static_cast<uint16_t>(loaded ? loaded->port : OscFile {}.port);
        m_source = MayaFlux::on_message_received(
            MayaFlux::Core::EndpointInfo {
                .transport = MayaFlux::Core::NetworkTransport::UDP,
                .role = MayaFlux::Core::EndpointRole::RECEIVE,
                .local_port = port },
            [state = m_state](const MayaFlux::Core::NetworkMessage& msg) {
                receive(*state, msg.data.data(), msg.data.size(), 0);
            },
            "osc_control");
        MF_PRINT("OSC on UDP port {}: /nonsense/{{rate, rate_end, jump, hold, pitch, pressure, glottis, release}}, /buzz/{{pitch, level, glide}}, /space/{{azimuth, elevation, replay}}, /hand/{{x, y}}, /glyph/pen, /grains/level, /pen/{{x, y, pressure}}, /tract/{{tongue, open, lips, level, pitch, place, narrow}}, /tune/{{touch, bend}}, {} routes in {}",
            port, loaded ? loaded->routes.size() : 0, m_file.string());
    }

    /**
     * @brief Put each setting that has had a value into @p config.
     * @return The settings put, as text; empty when none has had a value.
     */
    std::string apply(NonsenseConfig& config) const
    {
        std::string said;
        const auto value = [this](size_t i) { return m_state->values[i].load(std::memory_order_relaxed); };
        if (const double v = value(0); !std::isnan(v)) {
            config.rate = std::clamp(v, 0.0, 200.0);
            said += std::format(" rate {:.1f}", config.rate);
        }
        if (const double v = value(1); !std::isnan(v)) {
            config.rate_end = std::clamp(v, 0.0, 200.0);
            said += std::format(" rate_end {:.1f}", config.rate_end);
        }
        if (const double v = value(2); !std::isnan(v)) {
            config.jump = std::clamp(v, 0.0, 1.0);
            said += std::format(" jump {:.2f}", config.jump);
        }
        if (const double v = value(3); !std::isnan(v)) {
            config.hold = std::clamp(v, 0.0, 0.95);
            said += std::format(" hold {:.2f}", config.hold);
        }
        if (const double v = value(4); !std::isnan(v)) {
            const double semitones = std::clamp(v, -36.0, 36.0);
            config.pitch_ratio *= std::exp2(semitones / 12.0);
            said += std::format(" pitch {:+.1f} st", semitones);
        }
        if (const double v = value(5); !std::isnan(v)) {
            config.pressure = std::clamp(v, 0.0, 30000.0);
            said += std::format(" pressure {:.0f}", config.pressure);
        }
        if (const double v = value(6); !std::isnan(v)) {
            config.glottis = std::string(k_glottis[static_cast<size_t>(std::clamp(std::lround(v), 0L, 5L))]);
            said += " glottis " + config.glottis;
        }
        return said;
    }

    /** @brief On the frame: read osc.json again if it was saved, and print what was heard every 5 s. */
    void tick()
    {
        const auto now = std::chrono::steady_clock::now();
        if (now - m_checked >= std::chrono::seconds(1)) {
            m_checked = now;
            reload_if_saved();
        }
        if (now - m_printed >= std::chrono::seconds(5)) {
            const double seconds = std::chrono::duration<double>(now - m_printed).count();
            m_printed = now;
            print_heard(seconds);
        }
    }

private:
    using OSCMessage = MayaFlux::Core::InputValue::OSCMessage;

    struct Heard {
        size_t count {};
        std::string last;
    };

    /** Shared with the receive handler, which runs on the network thread and may outlive this. */
    struct State {
        std::array<std::atomic<double>, k_settings.size()> values;
        std::array<std::atomic<uint32_t>, k_settings.size()> taps {};
        /** Steady-clock nanoseconds when each setting last went above 0.5. */
        std::array<std::atomic<int64_t>, k_settings.size()> pressed_at {};
        MayaFlux::Memory::SnapshotCell<std::vector<OscRoute>> routes { std::vector<OscRoute> {} };
        std::mutex heard_mutex;
        std::map<std::string, Heard> heard;
        std::atomic<size_t> not_osc { 0 };
        std::atomic<size_t> replays { 0 };
        /// The largest shake heard since it was last taken: how far a /…/acc x y z reading's size is from 1 g.
        std::atomic<double> jolt { 0.0 };
        /** Set before the endpoint opens, read only on the network thread after. */
        std::shared_ptr<GlyphPen> pen;

        State()
        {
            for (auto& v : values) {
                v.store(NAN);
            }
        }
    };

    /** @brief One packet: a message, or a bundle whose elements are read in turn. */
    static void receive(State& s, const uint8_t* data, size_t size, int depth)
    {
        if (size >= 16 && std::memcmp(data, "#bundle", 8) == 0) {
            for (size_t at = 16; depth < 8 && at + 4 <= size;) {
                const size_t n = (size_t(data[at]) << 24) | (size_t(data[at + 1]) << 16) | (size_t(data[at + 2]) << 8) | data[at + 3];
                at += 4;
                if (n > size - at) {
                    break;
                }
                receive(s, data + at, n, depth + 1);
                at += n;
            }
            return;
        }

        MayaFlux::Core::NetworkMessage packet;
        packet.data.assign(data, data + size);
        const auto osc = MayaFlux::Portal::Network::as_osc(packet);
        if (!osc) {
            s.not_osc.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        {
            const std::scoped_lock lock(s.heard_mutex);
            auto& heard = s.heard[osc->address];
            ++heard.count;
            heard.last = arguments(*osc);
        }
        if (osc->address.ends_with("/acc")) {
            const auto x = osc->get_float(0);
            const auto y = osc->get_float(1);
            const auto z = osc->get_float(2);
            if (x && y && z) {
                const double shake = std::abs(std::sqrt(double(*x) * *x + double(*y) * *y + double(*z) * *z) - 1.0);
                double held = s.jolt.load(std::memory_order_relaxed);
                while (shake > held && !s.jolt.compare_exchange_weak(held, shake, std::memory_order_relaxed)) { }
            }
        }
        if (osc->address == "/glyph/pen") {
            if (s.pen) {
                const double pressure = osc->get_float(2).value_or(0.0F);
                s.pen->frame(osc->get_float(0).value_or(0.5F), osc->get_float(1).value_or(0.5F), pressure, pressure > 0.0);
            }
        } else if (osc->address == "/space/replay") {
            s.replays.fetch_add(1, std::memory_order_relaxed);
        } else if (osc->address == "/nonsense/release") {
            // Every setting, or the one named, goes back to the character's.
            const auto name = osc->get_string(0);
            for (size_t i = 0; i < k_settings.size(); ++i) {
                if (!name || *name == k_settings[i]) {
                    s.values[i].store(NAN);
                }
            }
        } else if (constexpr std::string_view own { "/nonsense/" }; osc->address.starts_with(own)) {
            set(s, std::string_view(osc->address).substr(own.size()), *osc, 0, nullptr);
        } else if (constexpr std::string_view buzz { "/buzz/" }; osc->address.starts_with(buzz)) {
            set(s, "buzz_" + osc->address.substr(buzz.size()), *osc, 0, nullptr);
        } else if (constexpr std::string_view space { "/space/" }; osc->address.starts_with(space)) {
            set(s, "space_" + osc->address.substr(space.size()), *osc, 0, nullptr);
        } else if (constexpr std::string_view hand { "/hand/" }; osc->address.starts_with(hand)) {
            set(s, "hand_" + osc->address.substr(hand.size()), *osc, 0, nullptr);
        } else if (constexpr std::string_view grains { "/grains/" }; osc->address.starts_with(grains)) {
            set(s, "grains_" + osc->address.substr(grains.size()), *osc, 0, nullptr);
        } else if (constexpr std::string_view pen { "/pen/" }; osc->address.starts_with(pen)) {
            set(s, "pen_" + osc->address.substr(pen.size()), *osc, 0, nullptr);
        } else if (constexpr std::string_view tract { "/tract/" }; osc->address.starts_with(tract)) {
            set(s, "tract_" + osc->address.substr(tract.size()), *osc, 0, nullptr);
        } else if (constexpr std::string_view tune { "/tune/" }; osc->address.starts_with(tune)) {
            set(s, "tune_" + osc->address.substr(tune.size()), *osc, 0, nullptr);
        }
        if (const auto routes = s.routes.read()) {
            for (const auto& route : *routes) {
                if (route.address == osc->address) {
                    set(s, route.setting, *osc, route.arg, &route);
                }
            }
        }
    }

    static void set(State& s, std::string_view setting, const OSCMessage& osc, uint32_t arg, const OscRoute* route)
    {
        const auto at = std::ranges::find(k_settings, setting);
        if (at == k_settings.end()) {
            return;
        }
        double value = NAN;
        if (const auto name = osc.get_string(arg); name && setting == "glottis") {
            const auto shape = std::ranges::find(k_glottis, *name);
            if (shape == k_glottis.end()) {
                return;
            }
            value = static_cast<double>(shape - k_glottis.begin());
        } else if (const auto number = osc.get_float(arg)) {
            value = route ? map(*route, *number) : *number;
        } else {
            return;
        }
        const auto i = static_cast<size_t>(at - k_settings.begin());
        const double was = s.values[i].exchange(value, std::memory_order_relaxed);
        const int64_t now = std::chrono::steady_clock::now().time_since_epoch().count();
        if (value > 0.5 && !(was > 0.5)) {
            s.pressed_at[i].store(now, std::memory_order_relaxed);
        } else if (!(value > 0.5) && was > 0.5) {
            if (const int64_t pressed = s.pressed_at[i].load(std::memory_order_relaxed); pressed != 0 && now - pressed < static_cast<int64_t>(k_tap_seconds * 1e9)) {
                s.taps[i].fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    static double map(const OscRoute& r, double x)
    {
        if (r.in_hi == r.in_lo) {
            return r.out_lo;
        }
        const double t = std::clamp((x - r.in_lo) / (r.in_hi - r.in_lo), 0.0, 1.0);
        return r.out_lo + t * (r.out_hi - r.out_lo);
    }

    static std::string arguments(const OSCMessage& osc)
    {
        std::string out;
        for (const auto& arg : osc.arguments) {
            std::visit([&out](const auto& v) {
                using V = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<V, std::string>) {
                    out += std::format(" \"{}\"", v);
                } else if constexpr (std::is_same_v<V, std::vector<uint8_t>>) {
                    out += std::format(" <{} bytes>", v.size());
                } else if constexpr (std::is_same_v<V, float>) {
                    out += std::format(" {:.4g}", v);
                } else {
                    out += std::format(" {}", v);
                }
            },
                arg);
        }
        return out;
    }

    std::optional<OscFile> read()
    {
        std::error_code ec;
        m_written = std::filesystem::last_write_time(m_file, ec);
        if (ec) {
            return std::nullopt;
        }
        MayaFlux::IO::JSONSerializer json;
        auto file = json.read<OscFile>(m_file.string());
        if (!file) {
            MF_WARN(MayaFlux::Journal::Component::USER, MayaFlux::Journal::Context::FileIO, "{}: {}", m_file.string(), json.last_error());
            return std::nullopt;
        }
        for (const auto& route : file->routes) {
            if (std::ranges::find(k_settings, route.setting) == k_settings.end()) {
                MF_WARN(MayaFlux::Journal::Component::USER, MayaFlux::Journal::Context::FileIO,
                    "{}: {} is routed to \"{}\", which is not a setting", m_file.string(), route.address, route.setting);
            }
        }
        return file;
    }

    void reload_if_saved()
    {
        std::error_code ec;
        if (std::filesystem::last_write_time(m_file, ec) == m_written || ec) {
            return;
        }
        const auto file = read();
        if (!file) {
            return;
        }
        // A setting only the routes taken out had set goes back to the character's.
        if (const auto old = m_state->routes.read()) {
            for (const auto& gone : *old) {
                const bool kept = std::ranges::any_of(file->routes, [&](const OscRoute& r) { return r.setting == gone.setting; });
                const auto at = std::ranges::find(k_settings, gone.setting);
                if (!kept && at != k_settings.end()) {
                    m_state->values[static_cast<size_t>(at - k_settings.begin())].store(NAN);
                }
            }
        }
        m_state->routes.publish(file->routes);
        MF_PRINT("{} read again: {} routes", m_file.string(), file->routes.size());
    }

    void print_heard(double seconds)
    {
        std::map<std::string, Heard> heard;
        {
            const std::scoped_lock lock(m_state->heard_mutex);
            heard.swap(m_state->heard);
        }
        const size_t junk = m_state->not_osc.exchange(0);
        if (heard.empty() && junk == 0) {
            return;
        }
        std::string text = "OSC heard:";
        for (const auto& [address, h] : heard) {
            text += std::format("\n    {}  {:.1f}/s {}", address, static_cast<double>(h.count) / seconds, h.last);
        }
        if (junk > 0) {
            text += std::format("\n    {} packets that are not OSC", junk);
        }
        NonsenseConfig probe;
        auto said = apply(probe);
        for (size_t i = index_of("buzz_pitch"); i < k_settings.size(); ++i) {
            if (const double v = value(i); !std::isnan(v)) {
                said += std::format(" {} {:.3g}", k_settings[i], v);
            }
        }
        if (!said.empty()) {
            text += "\n    settings:" + said;
        }
        MF_PRINT("{}", text);
    }

    std::filesystem::path m_file;
    std::filesystem::file_time_type m_written {};
    std::shared_ptr<State> m_state = std::make_shared<State>();
    std::shared_ptr<MayaFlux::Vruta::NetworkSource> m_source;
    std::chrono::steady_clock::time_point m_checked {};
    std::chrono::steady_clock::time_point m_printed = std::chrono::steady_clock::now();
};

} // namespace overtone

#include "OscControl.describe.hpp"
// NOLINTEND
