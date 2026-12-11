// The VocalTractLab backend classes, apart from MayaFlux: their headers open namespace std
// into the global one, so this file includes nothing of MayaFlux and builds without its
// precompiled header (see CMakeLists.txt).

#include "Vtl.hpp"

#include "VocalTractLabBackend/Speaker.h"
#include "VocalTractLabBackend/Synthesizer.h"
#include "VocalTractLabBackend/TdsModel.h"
#include "VocalTractLabBackend/Tube.h"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <thread>

namespace vtl {

struct Voice::Impl {
    std::unique_ptr<VocalTract> tract;
    std::vector<std::unique_ptr<::Glottis>> glottis;
    size_t selected {};
    TdsModel tds;
    Synthesizer synth;
    Tube tube;
};

Voice::Voice(const std::string& speaker_file)
    : m(std::make_unique<Impl>())
{
    // What vtlInitialize does, held here instead of in the API's globals. The speaker
    // allocates the tract and glottis models and leaves them to whoever loaded it.
    try {
        ::Speaker speaker(speaker_file);
        m->tract.reset(speaker.getVocalTract());
        for (auto* g : speaker.getGlottisModels()) {
            m->glottis.emplace_back(g);
        }
        m->selected = speaker.getSelectedGlottis();
    } catch (const std::exception& e) {
        throw std::runtime_error("VTL speaker " + speaker_file + " did not load: " + e.what());
    }
    if (!m->tract || m->selected >= m->glottis.size()) {
        throw std::runtime_error("VTL speaker " + speaker_file + " has no vocal tract or glottis");
    }
    // As vtlCalcTongueRootAutomatically(true), which the shape library was made with.
    m->tract->anatomy.automaticTongueRootCalc = true;
    m->tract->calculateAll();
    m->synth.init(m->glottis[m->selected].get(), m->tract.get(), &m->tds);
}

Voice::~Voice() = default;
Voice::Voice(Voice&&) noexcept = default;
Voice& Voice::operator=(Voice&&) noexcept = default;

Glottis Voice::glottis(const std::string& shape) const
{
    auto& model = *m->glottis[m->selected];
    const int index = model.getShapeIndex(shape);
    if (index < 0 || model.shape[static_cast<size_t>(index)].controlParam.size() != k_glottis_params) {
        throw std::invalid_argument("JD3's glottis has no shape \"" + shape + "\"");
    }
    Glottis out {};
    std::ranges::copy(model.shape[static_cast<size_t>(index)].controlParam, out.begin());
    return out;
}

std::vector<double> Voice::synthesize(const Job& job, const std::atomic<bool>* stop)
{
    // vtlSynthBlock's loop, with the tube made here: Synthesizer::add(params, params)
    // keeps its tube in a function static, which voices side by side would share.
    const size_t count = std::min(job.tract.size(), job.glottis.size());
    std::vector<double> audio;
    if (count < 2) {
        return audio;
    }
    audio.reserve((count - 1) * k_step);
    m->synth.reset();
    std::vector<double> chunk;
    double glottis[k_glottis_params];
    for (size_t i = 0; i < count; ++i) {
        if (stop && stop->load(std::memory_order_relaxed)) {
            break;
        }
        for (int k = 0; k < k_tract_params; ++k) {
            m->tract->param[k].x = job.tract[i][static_cast<size_t>(k)];
        }
        m->tract->calculateAll();
        m->tract->getTube(&m->tube);
        std::ranges::copy(job.glottis[i], glottis);
        chunk.clear();
        m->synth.add(glottis, &m->tube, i == 0 ? 0 : k_step, chunk);
        audio.insert(audio.end(), chunk.begin(), chunk.end());
    }
    return audio;
}

Choir::Choir(const std::string& speaker_file, unsigned workers)
{
    if (workers == 0) {
        const unsigned cores = std::max(1U, std::thread::hardware_concurrency());
        workers = cores > 2 ? cores - 2 : 1;
    }
    m_voices.reserve(workers);
    m_voices.emplace_back(speaker_file);
    // The rest load side by side: each reads and computes its own speaker.
    std::vector<std::optional<Voice>> rest(workers - 1);
    std::vector<std::exception_ptr> errors(workers - 1);
    {
        std::vector<std::jthread> loading;
        for (unsigned w = 1; w < workers; ++w) {
            loading.emplace_back([&, w] {
                try {
                    rest[w - 1].emplace(speaker_file);
                } catch (...) {
                    errors[w - 1] = std::current_exception();
                }
            });
        }
    }
    for (unsigned w = 1; w < workers; ++w) {
        if (errors[w - 1]) {
            std::rethrow_exception(errors[w - 1]);
        }
        m_voices.push_back(std::move(*rest[w - 1]));
    }
}

std::vector<std::vector<double>> Choir::render(const std::vector<Job>& jobs, const std::atomic<bool>* stop)
{
    // Each worker keeps one Voice, so the pool is threads by hand rather than a task
    // scheduler that would move work between threads.
    std::vector<std::vector<double>> out(jobs.size());
    std::vector<std::exception_ptr> errors(m_voices.size());
    std::atomic<size_t> next { 0 };
    {
        std::vector<std::jthread> workers;
        const size_t n = std::min(m_voices.size(), jobs.size());
        for (size_t w = 0; w < n; ++w) {
            workers.emplace_back([&, w] {
                try {
                    for (size_t j = next++; j < jobs.size(); j = next++) {
                        out[j] = m_voices[w].synthesize(jobs[j], stop);
                    }
                } catch (...) {
                    errors[w] = std::current_exception();
                }
            });
        }
    }
    for (const auto& e : errors) {
        if (e) {
            std::rethrow_exception(e);
        }
    }
    return out;
}

std::vector<double> render_long(Choir& choir, const Job& job, std::vector<size_t> cuts,
    double preroll, double xfade, const std::atomic<bool>* stop)
{
    const size_t count = std::min(job.tract.size(), job.glottis.size());
    if (count < 2) {
        return {};
    }
    std::ranges::sort(cuts);
    std::erase_if(cuts, [count](size_t c) { return c == 0 || c + 2 >= count; });
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());

    std::vector<size_t> bounds { 0 };
    bounds.insert(bounds.end(), cuts.begin(), cuts.end());
    bounds.push_back(count - 1);

    const size_t pre = states(preroll);
    const size_t ext = states(xfade + 0.06);
    std::vector<Job> pieces;
    for (size_t p = 0; p + 1 < bounds.size(); ++p) {
        const size_t a = bounds[p];
        const size_t b = std::min(bounds[p + 1] + ext, count - 1);
        Job piece;
        if (a > 0) {
            piece.tract.assign(pre, job.tract[a]);
            piece.glottis.assign(pre, job.glottis[a]);
        }
        piece.tract.insert(piece.tract.end(), job.tract.begin() + static_cast<std::ptrdiff_t>(a),
            job.tract.begin() + static_cast<std::ptrdiff_t>(b + 1));
        piece.glottis.insert(piece.glottis.end(), job.glottis.begin() + static_cast<std::ptrdiff_t>(a),
            job.glottis.begin() + static_cast<std::ptrdiff_t>(b + 1));
        pieces.push_back(std::move(piece));
    }
    auto audio = choir.render(pieces, stop);

    std::vector<double> out = std::move(audio[0]);
    const auto fade = static_cast<size_t>(xfade * k_rate);
    for (size_t p = 1; p < audio.size(); ++p) {
        std::vector<double>& next = audio[p];
        const size_t drop = std::min(next.size(), pre * static_cast<size_t>(k_step));
        const size_t start = bounds[p] * k_step;
        const auto period = static_cast<size_t>(k_rate / std::max(job.glottis[bounds[p]][0], 40.0));
        if (start < period || start + period > out.size()) {
            out.insert(out.end(), next.begin() + static_cast<std::ptrdiff_t>(drop), next.end());
            continue;
        }
        // Shift the new piece by up to a period so it lines up with the old one around the cut.
        const std::span<const double> ref(out.data() + start - period, 2 * period);
        const std::span<const double> body(next.data() + drop, next.size() - drop);
        double best = -1e300;
        size_t shift = 0;
        for (size_t s = 0; s < period && s + ref.size() <= body.size(); ++s) {
            double c = 0.0;
            for (size_t i = 0; i < ref.size(); ++i) {
                c += body[s + i] * ref[i];
            }
            if (c > best) {
                best = c;
                shift = s;
            }
        }
        const size_t from = std::min(body.size(), shift + period);
        const std::span<const double> tail = body.subspan(from);
        const size_t n = std::min({ fade, tail.size(), out.size() - start });
        out.resize(start + std::max(n, tail.size()));
        for (size_t i = 0; i < tail.size(); ++i) {
            if (i < n) {
                const double w = n > 1 ? static_cast<double>(i) / static_cast<double>(n - 1) : 1.0;
                out[start + i] = out[start + i] * (1.0 - w) + tail[i] * w;
            } else {
                out[start + i] = tail[i];
            }
        }
    }
    out.resize(std::min(out.size(), (count - 1) * static_cast<size_t>(k_step)));
    return out;
}

} // namespace vtl
