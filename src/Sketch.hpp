#pragma once

#include "Glyphs.hpp"

#include "MayaFlux/MayaFlux.hpp"

#include <deque>

/**
 * @file Sketch.hpp
 * @brief A window that draws the pens: ink where a pen touched, fading away, and a dot where each pen is.
 */

namespace overtone {

/**
 * @class Sketch
 * @brief Ink from the tablet, /glyph/pen and the air pen (a ring), drawn as points in a window of its own.
 *
 * Ink is laid while a pen is down, brighter for more pressure, and fades out over k_ink_seconds, so
 * the last strokes stay readable and old ones make room. Each pen also shows where it is: grey while
 * up, coral while down. Pen y runs downwards, as on the tablet. Make it and call update() on the frame.
 */
class Sketch {
public:
    static constexpr size_t k_points = 4096;
    static constexpr double k_ink_seconds = 20.0;

    explicit Sketch(std::vector<std::shared_ptr<const GlyphPen>> pens)
        : m_pens(std::move(pens))
        , m_last(m_pens.size())
        , m_seen(m_pens.size(), false)
    {
        using namespace MayaFlux;
        m_window = create_window({ .title = "Sketch · DAS-DING", .width = 960, .height = 600 });
        m_points = vega.PointCollectionNode(k_points) | Graphics;
        m_geometry = vega.GeometryBuffer(m_points) | Graphics;
        m_geometry->setup_rendering({ .target_window = m_window });
        m_window->show();
    }

    /** @brief On the frame: take each pen's position, lay ink where it is down, and draw. */
    void update(double seconds)
    {
        for (size_t i = 0; i < m_pens.size(); ++i) {
            const auto now = m_pens[i]->now();
            auto& last = m_last[i];
            const bool moved = !last || std::hypot(now.x - last->x, now.y - last->y) > 0.002 || now.contact != last->contact;
            if (!moved) {
                continue;
            }
            // A pen that never moves from where it starts is not in use: no dot for it.
            m_seen[i] = m_seen[i] || last.has_value() || now.contact;
            last = now;
            if (now.contact) {
                m_ink.push_back({ now.x, now.y, std::clamp(now.pressure, 0.0, 1.0), seconds });
            }
        }
        while (!m_ink.empty() && (seconds - m_ink.front().when > k_ink_seconds || m_ink.size() > k_points - m_pens.size())) {
            m_ink.pop_front();
        }

        std::vector<MayaFlux::Kakshya::PointVertex> points;
        points.reserve(m_ink.size() + m_pens.size());
        for (const auto& ink : m_ink) {
            const auto fade = static_cast<float>(1.0 - (seconds - ink.when) / k_ink_seconds);
            const auto bright = static_cast<float>(0.45 + 0.55 * ink.pressure);
            points.push_back({ .position = at(ink.x, ink.y), .color = { bright, bright, bright * 0.92F, fade }, .size = 3.0F + 5.0F * fade });
        }
        for (size_t i = 0; i < m_last.size(); ++i) {
            if (const auto& last = m_last[i]; last && m_seen[i]) {
                const glm::vec4 tone = last->contact ? glm::vec4(1.0F, 0.45F, 0.38F, 1.0F) : glm::vec4(0.55F, 0.55F, 0.6F, 0.9F);
                points.push_back({ .position = at(last->x, last->y), .color = tone, .size = 14.0F });
            }
        }
        m_points->set_points(points);
    }

private:
    struct Ink {
        double x;
        double y;
        double pressure;
        double when;
    };

    /** A pen's place (0..1, y down) in the window's coordinates (-1..1, y up). */
    static glm::vec3 at(double x, double y)
    {
        return { static_cast<float>(std::clamp(x, 0.0, 1.0) * 2.0 - 1.0), static_cast<float>(1.0 - std::clamp(y, 0.0, 1.0) * 2.0), 0.0F };
    }

    std::vector<std::shared_ptr<const GlyphPen>> m_pens;
    std::vector<std::optional<GlyphPen::Now>> m_last;
    std::vector<bool> m_seen;
    std::deque<Ink> m_ink;
    std::shared_ptr<MayaFlux::Core::Window> m_window;
    std::shared_ptr<MayaFlux::Nodes::GpuSync::PointCollectionNode> m_points;
    std::shared_ptr<MayaFlux::Buffers::GeometryBuffer> m_geometry;
};

} // namespace overtone
