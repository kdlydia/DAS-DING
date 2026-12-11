#pragma once

#include "Tract.hpp"

#include "MayaFlux/MayaFlux.hpp"

/**
 * @file Mouth.hpp
 * @brief The live tract drawn as Pink Trombone draws it: the tube from the glottis (left) to the lips (right).
 */

namespace overtone {

/**
 * @class Mouth
 * @brief The tract's diameters as a mirrored outline, upper and lower walls, filled with points.
 *
 * Each of the 44 sections is drawn as wide as the tube is there, so the tongue shows as a narrowing,
 * and so does a place narrowed with /tract/place. Brighter while the voice sounds. mf_follow's
 * VocalTract has no nasal branch, so there is none to draw. The diameters are read from the tract's
 * atomics, which the audio thread stores once per block. Make it on the frame and call update() there.
 */
class Mouth {
public:
    /** Columns of points per section; rows are as far apart on screen as columns. */
    static constexpr size_t k_per_section = 5;
    static constexpr size_t k_points = 24000;
    static constexpr uint32_t k_width = 960;
    static constexpr uint32_t k_height = 480;
    /** Window units (half-height 1) per cm of diameter: the widest mouth, about 3.3 cm, is 0.8. */
    static constexpr double k_scale = 0.24;
    /** How far the tube reaches toward the left and right edges. */
    static constexpr double k_reach = 0.92;

    explicit Mouth(std::shared_ptr<const TractEngine> tract)
        : m_tract(std::move(tract))
    {
        using namespace MayaFlux;
        m_window = create_window({ .title = "mouth · das-ding", .width = k_width, .height = k_height });
        m_points = vega.PointCollectionNode(k_points) | Graphics;
        m_geometry = vega.GeometryBuffer(m_points) | Graphics;
        m_geometry->setup_rendering({ .target_window = m_window });
        m_window->show();
        m_shown.reserve(k_points);
    }

    /** @brief On the frame: take the tract's diameters and level, and draw. */
    void update()
    {
        const auto d = m_tract->diameters();
        if (d.size() < 2) {
            return;
        }
        const double bright = 0.25 + 0.75 * std::sqrt(std::clamp(m_tract->level(), 0.0, 1.0));
        const glm::vec4 fill { glm::vec3(0.85F, 0.36F, 0.46F) * static_cast<float>(bright), 1.0F };
        const glm::vec4 wall { glm::vec3(1.0F, 0.84F, 0.88F) * static_cast<float>(bright), 1.0F };

        const size_t columns = (d.size() - 1) * k_per_section + 1;
        const double dx = 2.0 * k_reach / static_cast<double>(columns - 1);
        const double dy = dx * static_cast<double>(k_width) / static_cast<double>(k_height);
        const auto put = [this](double x, double y, const glm::vec4& color, float size) {
            if (m_shown.size() < k_points) {
                m_shown.push_back({ .position = { static_cast<float>(x), static_cast<float>(y), 0.0F }, .color = color, .size = size });
            }
        };

        m_shown.clear();
        double last = -1.0;
        for (size_t c = 0; c < columns; ++c) {
            const double along = static_cast<double>(c) / static_cast<double>(k_per_section);
            const size_t s = std::min(static_cast<size_t>(along), d.size() - 2);
            const double t = along - static_cast<double>(s);
            const double half = std::min(0.95, (d[s] + (d[s + 1] - d[s]) * t) * k_scale);
            const double x = -k_reach + dx * static_cast<double>(c);

            // The inside, in rows that line up from column to column.
            for (double y = 0.0; y <= half - 0.5 * dy; y += dy) {
                put(x, y, fill, 4.5F);
                if (y > 0.0) {
                    put(x, -y, fill, 4.5F);
                }
            }
            // The walls, with a steep step between two columns filled in so they stay unbroken.
            if (last >= 0.0 && std::abs(half - last) > dy) {
                const double step = half > last ? dy : -dy;
                for (double y = last + step; std::abs(half - y) > dy * 0.5 && (half - y) * step > 0.0; y += step) {
                    put(x, y, wall, 6.0F);
                    put(x, -y, wall, 6.0F);
                }
            }
            put(x, half, wall, 6.0F);
            put(x, -half, wall, 6.0F);
            last = half;
        }
        m_points->set_points(m_shown);
    }

private:
    std::shared_ptr<const TractEngine> m_tract;
    std::vector<MayaFlux::Kakshya::PointVertex> m_shown;
    std::shared_ptr<MayaFlux::Core::Window> m_window;
    std::shared_ptr<MayaFlux::Nodes::GpuSync::PointCollectionNode> m_points;
    std::shared_ptr<MayaFlux::Buffers::GeometryBuffer> m_geometry;
};

} // namespace overtone
