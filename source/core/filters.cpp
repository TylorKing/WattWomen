#include "filters.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>
#include <utility>

namespace um {
namespace {

constexpr double kMissing = std::numeric_limits<double>::quiet_NaN();
constexpr double kPi = std::numbers::pi;
constexpr int kKinds = static_cast<int>(Filter::Count);
constexpr std::size_t kTuningReadings = 1800;
constexpr std::size_t kWarmUp = 2000;  // readings a Kalman filter sees before the first one shown

// A stretch of one unbroken run: the times and values that go into a step, and
// the usual time between the readings of the whole run.
struct Signal {
    std::vector<double> t, v;
    double dt = 1;
    std::size_t size() const { return v.size(); }
};

// ---------------------------------------------------------------- spikes

void spikes(const Signal& s, double window, double threshold, std::vector<double>& out) {
    const auto half = static_cast<std::size_t>(std::max(1.0, std::floor(window / s.dt / 2 + 0.01)));
    std::vector<double> near, away;
    const auto middle = [](std::vector<double>& values) {
        const auto at = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
        std::nth_element(values.begin(), at, values.end());
        if (values.size() % 2) return *at;
        return (*at + *std::max_element(values.begin(), at)) / 2;
    };
    for (std::size_t i = 0; i < s.size(); ++i) {
        const std::size_t low = i > half ? i - half : 0;
        const std::size_t high = std::min(s.size(), i + half + 1);
        near.assign(s.v.begin() + static_cast<std::ptrdiff_t>(low), s.v.begin() + static_cast<std::ptrdiff_t>(high));
        const double median = middle(near);
        away.clear();
        for (const double v : near) away.push_back(std::abs(v - median));
        // 1.4826 times the median distance is the deviation of normal noise. A
        // meter's steady readings are mostly equal, which makes that distance
        // zero; the mean distance stands in then, so that the threshold counts.
        double deviation = 1.4826 * middle(away);
        if (deviation == 0) {
            double sum = 0;
            for (const double d : away) sum += d;
            deviation = 1.2533 * sum / static_cast<double>(away.size());
        }
        out[i] = std::abs(s.v[i] - median) > threshold * deviation ? median : s.v[i];
    }
}

// ---------------------------------------------------------------- moving average

void average(const Signal& s, double window, bool centred, std::vector<double>& out) {
    const double before = centred ? window / 2 : window;
    const double after = centred ? window / 2 : 0;
    double sum = 0;
    std::size_t low = 0, high = 0;  // [low, high) is what is in the sum
    for (std::size_t i = 0; i < s.size(); ++i) {
        while (high < s.size() && (high <= i || s.t[high] - s.t[i] <= after)) sum += s.v[high++];
        // The oldest moment of a trailing window is not part of it.
        while (low < i && (centred ? s.t[i] - s.t[low] > before : s.t[i] - s.t[low] >= before)) sum -= s.v[low++];
        out[i] = sum / static_cast<double>(high - low);
    }
}

// ---------------------------------------------------------------- exponential

void exponential(const Signal& s, double tau, std::vector<double>& out) {
    double y = s.v.front();
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i) y += -std::expm1(-(s.t[i] - s.t[i - 1]) / tau) * (s.v[i] - y);
        out[i] = y;
    }
}

// ---------------------------------------------------------------- Savitzky-Golay

void savitzky_golay(const Signal& s, double window, int order, std::vector<double>& out) {
    constexpr int kMost = 5;  // coefficients of a polynomial of order 4
    const int terms = order + 1;
    const auto half = static_cast<std::size_t>(
        std::max(static_cast<double>(order / 2 + 1), std::floor(window / s.dt / 2 + 0.01)));
    const std::size_t width = 2 * half + 1;
    for (std::size_t i = 0; i < s.size(); ++i) {
        // Centred; at the ends of a run the window stays inside and keeps its size.
        std::size_t low = i > half ? i - half : 0;
        if (low + width > s.size()) low = s.size() > width ? s.size() - width : 0;
        const std::size_t high = std::min(s.size(), low + width);
        out[i] = s.v[i];
        if (high - low < static_cast<std::size_t>(terms)) continue;  // too few readings to fit

        // Least squares a0 + a1 x + ..., read at x = 0, the reading itself.
        double moment[2 * kMost - 1]{}, right[kMost]{};
        for (std::size_t j = low; j < high; ++j) {
            const double x = (s.t[j] - s.t[i]) / window * 2;
            const double y = s.v[j] - s.v[i];
            double power = 1;
            for (int k = 0; k < 2 * terms - 1; ++k) {
                moment[k] += power;
                if (k < terms) right[k] += power * y;
                power *= x;
            }
        }
        double m[kMost][kMost + 1];
        for (int r = 0; r < terms; ++r) {
            for (int c = 0; c < terms; ++c) m[r][c] = moment[r + c];
            m[r][terms] = right[r];
        }
        bool solvable = true;
        for (int c = 0; c < terms && solvable; ++c) {
            int pivot = c;
            for (int r = c + 1; r < terms; ++r) {
                if (std::abs(m[r][c]) > std::abs(m[pivot][c])) pivot = r;
            }
            solvable = std::abs(m[pivot][c]) > 1e-10;
            if (!solvable) break;
            std::swap(m[c], m[pivot]);
            for (int r = c + 1; r < terms; ++r) {
                const double factor = m[r][c] / m[c][c];
                for (int k = c; k <= terms; ++k) m[r][k] -= factor * m[c][k];
            }
        }
        if (!solvable) continue;
        double a[kMost]{};
        for (int r = terms - 1; r >= 0; --r) {
            double rest = m[r][terms];
            for (int c = r + 1; c < terms; ++c) rest -= m[r][c] * a[c];
            a[r] = rest / m[r][r];
        }
        out[i] = s.v[i] + a[0];
    }
}

// ---------------------------------------------------------------- FFT

std::size_t power_of_two(std::size_t at_least) {
    std::size_t n = 1;
    while (n < at_least) n *= 2;
    return n;
}

// Radix-2, in place. The size must be a power of two.
void fft(std::vector<std::complex<double>>& a, bool inverse) {
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    std::vector<std::complex<double>> roots;
    for (std::size_t len = 2; len <= n; len *= 2) {
        const double angle = (inverse ? 2 : -2) * kPi / static_cast<double>(len);
        roots.resize(len / 2);
        for (std::size_t k = 0; k < len / 2; ++k) roots[k] = std::polar(1.0, angle * static_cast<double>(k));
        for (std::size_t i = 0; i < n; i += len) {
            for (std::size_t k = 0; k < len / 2; ++k) {
                const auto u = a[i + k];
                const auto v = a[i + k + len / 2] * roots[k];
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
        }
    }
    if (inverse) {
        for (auto& x : a) x /= static_cast<double>(n);
    }
}

// ---------------------------------------------------------------- FIR low-pass

// Readings on each side, and the taps from the middle outwards. Empty if the
// cut-off is above what the readings can show.
std::vector<double> fir_taps(double dt, double period, double transition, bool blackman) {
    const double cutoff = dt / period;  // cycles per reading
    if (cutoff >= 0.5) return {};
    const double width = cutoff * transition / 100;
    const auto half = static_cast<std::size_t>(std::clamp(std::ceil((blackman ? 2.75 : 1.65) / width), 1.0, 20000.0));
    std::vector<double> taps(half + 1);
    for (std::size_t k = 0; k <= half; ++k) {
        const double x = static_cast<double>(k);
        const double sinc = k ? std::sin(2 * kPi * cutoff * x) / (kPi * x) : 2 * cutoff;
        const double at = kPi * x / static_cast<double>(half);
        taps[k] = sinc * (blackman ? 0.42 + 0.5 * std::cos(at) + 0.08 * std::cos(2 * at) : 0.54 + 0.46 * std::cos(at));
    }
    return taps;
}

void fir(const Signal& s, const FilterStep& step, std::vector<double>& out) {
    const std::vector<double> taps = fir_taps(s.dt, step.value[0], step.value[1], step.value[2] > 0);
    if (taps.empty()) {
        out = s.v;
        return;
    }
    const std::size_t half = taps.size() - 1;
    const std::size_t n = s.size();
    // Near an end of the run the taps that reach beyond it are left out, and the
    // others weigh more.
    if (static_cast<double>(n) * static_cast<double>(2 * half + 1) < 2e6) {
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t low = i > half ? i - half : 0;
            const std::size_t high = std::min(n, i + half + 1);
            double sum = 0, weight = 0;
            for (std::size_t j = low; j < high; ++j) {
                const double tap = taps[j > i ? j - i : i - j];
                sum += tap * s.v[j];
                weight += tap;
            }
            out[i] = sum / weight;
        }
        return;
    }
    // The same by FFT. The kernel is real and even, so one pass carries the
    // readings in the real part and their weights in the imaginary part.
    const std::size_t size = power_of_two(n + 2 * half);
    std::vector<std::complex<double>> data(size), kernel(size);
    const double level = s.v.front();
    for (std::size_t i = 0; i < n; ++i) data[i] = {s.v[i] - level, 1.0};
    for (std::size_t k = 0; k <= half; ++k) {
        kernel[k] = taps[k];
        if (k) kernel[size - k] = taps[k];
    }
    fft(data, false);
    fft(kernel, false);
    for (std::size_t i = 0; i < size; ++i) data[i] *= kernel[i].real();
    fft(data, true);
    for (std::size_t i = 0; i < n; ++i) out[i] = level + data[i].real() / data[i].imag();
}

// ---------------------------------------------------------------- FFT blocks

// Low-passes the readings [low, high) as one block.
std::vector<double> block(const Signal& s, std::size_t low, std::size_t high, double period, double roll_off) {
    const std::size_t n = high - low;
    // The straight line through the block is kept as it is: an FFT treats a
    // block as repeating, and a slope would look like a jump.
    double mean_t = 0, mean_v = 0;
    for (std::size_t i = low; i < high; ++i) {
        mean_t += s.t[i] - s.t[low];
        mean_v += s.v[i];
    }
    mean_t /= static_cast<double>(n);
    mean_v /= static_cast<double>(n);
    double up = 0, across = 0;
    for (std::size_t i = low; i < high; ++i) {
        const double x = s.t[i] - s.t[low] - mean_t;
        up += x * (s.v[i] - mean_v);
        across += x * x;
    }
    const double slope = across > 0 ? up / across : 0;
    const auto line = [&](std::size_t i) { return mean_v + slope * (s.t[i] - s.t[low] - mean_t); };

    // Twice as long, mirrored at both ends, so that the repetition is seamless.
    const std::size_t size = power_of_two(2 * n);
    std::vector<std::complex<double>> data(size);
    for (std::size_t j = 0; j < size; ++j) {
        std::size_t k = j;
        if (j >= n) k = j - n < size - j ? n - 1 - std::min(j - n, n - 1) : std::min(size - 1 - j, n - 1);
        data[j] = s.v[low + k] - line(low + k);
    }
    fft(data, false);
    const double cut = 1 / period;  // Hz
    const double width = cut * roll_off / 100;
    for (std::size_t k = 0; k < size; ++k) {
        const double f = static_cast<double>(std::min(k, size - k)) / (static_cast<double>(size) * s.dt);
        // A roll-off around the cut-off instead of a brick wall, for less ringing.
        const double over = width > 0 ? std::clamp((f - cut) / width + 0.5, 0.0, 1.0) : f > cut ? 1.0 : 0.0;
        data[k] *= 0.5 * (1 + std::cos(kPi * over));
    }
    fft(data, true);
    std::vector<double> out(n);
    for (std::size_t i = 0; i < n; ++i) out[i] = data[i].real() + line(low + i);
    return out;
}

// Readings in one block.
std::size_t block_size(double dt, double period) {
    return power_of_two(static_cast<std::size_t>(std::max(16.0, std::ceil(4 * period / dt))));
}

// Blocks overlap by half and are blended, so that no seams show. They are placed
// by the clock, so that the trace does not shift while new readings arrive.
void fft_blocks(const Signal& s, double period, double roll_off, std::vector<double>& out) {
    if (s.dt / period >= 0.5) {
        out = s.v;
        return;
    }
    const std::size_t size = block_size(s.dt, period);
    const double hop = static_cast<double>(size) * s.dt / 2;
    const auto first_at = [&](double time) {
        return static_cast<std::size_t>(std::lower_bound(s.t.begin(), s.t.end(), time) - s.t.begin());
    };

    std::vector<double> sum(s.size()), weight(s.size());
    const double last = std::floor(s.t.back() / hop);
    for (double k = std::floor(s.t.front() / hop) - 1; k <= last; ++k) {
        const double start = k * hop;
        const std::size_t a = first_at(start);
        const std::size_t b = first_at(start + 2 * hop);
        if (a >= b) continue;
        // A full block, even where the run ends inside it.
        const std::size_t count = std::min(std::max(size, b - a), s.size());
        const std::size_t low = std::min(a, s.size() - count);
        const std::vector<double> filtered = block(s, low, low + count, period, roll_off);
        for (std::size_t i = a; i < b; ++i) {
            const double hann = std::sin(kPi * (s.t[i] - start) / (2 * hop));
            const double w = hann * hann + 1e-9;
            sum[i] += w * filtered[i - low];
            weight[i] += w;
        }
    }
    for (std::size_t i = 0; i < s.size(); ++i) out[i] = sum[i] / weight[i];
}

// ---------------------------------------------------------------- Kalman

// Runs forward only: what it shows at a moment uses nothing later.
void kalman(const Signal& s, const KalmanTuning& tuning, double step_detect, std::vector<double>& out) {
    const double r = std::max(tuning.noise, 1e-12);
    double x = s.v.front();
    double p = r;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i) {
            double predicted = p + tuning.ratio * r * (s.t[i] - s.t[i - 1]);
            const double error = s.v[i] - x;
            // Far more than the noise explains: the load has changed. Follow at once.
            if (error * error > step_detect * step_detect * (predicted + r)) predicted += error * error;
            const double gain = predicted / (predicted + r);
            x += gain * error;
            p = (1 - gain) * predicted;
        }
        out[i] = x;
    }
}

// Gain of the steady filter, for readings `dt` apart.
double steady_gain(double ratio, double dt) {
    const double q = ratio * dt;
    const double predicted = (q + std::sqrt(q * q + 4 * q)) / 2;
    return predicted / (predicted + 1);
}

// Maximum likelihood over the ratio; the noise follows from each candidate.
// A missing value, a gap or a step back in time starts afresh.
KalmanTuning tune(const std::vector<double>& t, const std::vector<double>& v) {
    const std::size_t n = v.size();
    const auto joined = [&](std::size_t i) {
        if (i == 0 || std::isnan(v[i - 1]) || std::isnan(v[i])) return false;
        const double step = t[i] - t[i - 1];
        return step >= 0 && step <= kGapSeconds;
    };

    // The meter's resolution: the smallest change it ever shows.
    double step = std::numeric_limits<double>::infinity();
    double time = 0;
    std::size_t pairs = 0;
    for (std::size_t i = 1; i < n; ++i) {
        if (!joined(i)) continue;
        const double change = std::abs(v[i] - v[i - 1]);
        if (change > 1e-9) step = std::min(step, change);
        time += t[i] - t[i - 1];
        ++pairs;
    }
    KalmanTuning best;
    if (pairs < 8 || std::isinf(step)) return best;  // too little to judge: follow the readings
    const double quantisation = step * step / 12;
    const double dt = time / static_cast<double>(pairs);

    double best_score = std::numeric_limits<double>::infinity();
    std::vector<std::pair<double, double>> errors;  // normalised square, log of its variance
    for (int e = -16; e <= 8; ++e) {
        const double ratio = std::pow(10.0, e / 4.0);
        errors.clear();
        double x = 0, p = 1;
        for (std::size_t i = 0; i < n; ++i) {
            if (!joined(i)) {
                if (!std::isnan(v[i])) x = v[i], p = 1;
                continue;
            }
            const double predicted = p + ratio * (t[i] - t[i - 1]);
            const double variance = predicted + 1;
            const double error = v[i] - x;
            errors.push_back({error * error / variance, std::log(variance)});
            const double gain = predicted / variance;
            x += gain * error;
            p = (1 - gain) * predicted;
        }
        // Steps of the load are not noise: leave out the largest twentieth.
        std::size_t kept = errors.size();
        if (kept >= 20) {
            kept -= kept / 20;
            std::nth_element(errors.begin(), errors.begin() + static_cast<std::ptrdiff_t>(kept), errors.end());
        }
        double squares = 0, logs = 0;
        for (std::size_t i = 0; i < kept; ++i) {
            squares += errors[i].first;
            logs += errors[i].second;
        }
        const double count = static_cast<double>(kept);
        double noise = squares / count;
        if (kept < errors.size()) noise /= 0.759;  // what leaving those out took away
        noise = std::max(noise, quantisation);
        const double score = count * std::log(noise) + logs + squares / noise;
        if (score < best_score) {
            best_score = score;
            best.ratio = ratio;
            best.noise = noise;
        }
    }
    best.seconds = (2 / steady_gain(best.ratio, dt) - 1) * dt;
    return best;
}

// ---------------------------------------------------------------- the chain

// How far, in readings' time, a step looks beyond the reading it computes.
double reach(const FilterStep& step, double dt) {
    switch (step.kind) {
        case Filter::Spikes:
        case Filter::Average:
        case Filter::SavitzkyGolay: return step.value[0] + 8 * dt;
        case Filter::Exponential: return 14 * step.value[0];  // older readings have no weight left
        case Filter::Fir: {
            const std::size_t taps = fir_taps(dt, step.value[0], step.value[1], step.value[2] > 0).size();
            return static_cast<double>(taps) * dt;
        }
        case Filter::Fft: return 2 * static_cast<double>(block_size(dt, step.value[0])) * dt;
        case Filter::Kalman: return static_cast<double>(kWarmUp) * dt;
        default: return 0;
    }
}

void apply(Signal& s, const FilterStep& step, const KalmanTuning& tuning) {
    std::vector<double> out(s.size());
    switch (step.kind) {
        case Filter::Spikes: spikes(s, step.value[0], step.value[1], out); break;
        case Filter::Average: average(s, step.value[0], step.value[1] > 0, out); break;
        case Filter::Exponential: exponential(s, step.value[0], out); break;
        case Filter::SavitzkyGolay: savitzky_golay(s, step.value[0], step.value[1] > 0 ? 4 : 2, out); break;
        case Filter::Fir: fir(s, step, out); break;
        case Filter::Fft: fft_blocks(s, step.value[0], step.value[1], out); break;
        case Filter::Kalman: {
            KalmanTuning used = tuning;
            if (step.value[0] > 0) used.ratio = step.value[1];
            kalman(s, used, step.value[2], out);
            break;
        }
        default: return;
    }
    s.v = std::move(out);
}

// The tuning each step of the chain needs: only Kalman filters have one.
std::vector<KalmanTuning> tunings_of(const History& history, Metric metric, const FilterChain& chain) {
    std::vector<KalmanTuning> tunings(chain.size());
    for (std::size_t i = 0; i < chain.size(); ++i) {
        if (!chain[i].on || chain[i].kind != Filter::Kalman) continue;
        const FilterChain before(chain.begin(), chain.begin() + static_cast<std::ptrdiff_t>(i));
        tunings[i] = tune_kalman(history, metric, before);
    }
    return tunings;
}

}  // namespace

std::size_t value_count(Filter kind) {
    switch (kind) {
        case Filter::Exponential: return 1;
        case Filter::Spikes:
        case Filter::Average:
        case Filter::SavitzkyGolay:
        case Filter::Fft: return 2;
        case Filter::Fir:
        case Filter::Kalman: return 3;
        default: return 0;
    }
}

ValueRange value_range(Filter kind, std::size_t index) {
    switch (kind) {
        case Filter::Spikes: return index == 0 ? ValueRange{3, 61, 5} : ValueRange{0, 10, 3};
        case Filter::Average: return index == 0 ? ValueRange{2, 600, 10} : ValueRange{0, 1, 0, true};
        case Filter::Exponential: return {0.5, 600, 5};
        case Filter::SavitzkyGolay: return index == 0 ? ValueRange{5, 301, 20} : ValueRange{0, 1, 0, true};
        case Filter::Fir:
            if (index == 0) return {2, 600, 30};
            return index == 1 ? ValueRange{25, 200, 100} : ValueRange{0, 1, 0, true};
        case Filter::Fft: return index == 0 ? ValueRange{2, 600, 30} : ValueRange{0, 100, 40};
        case Filter::Kalman:
            if (index == 0) return {0, 1, 0, true};
            return index == 1 ? ValueRange{0.0001, 100, 0.03} : ValueRange{1, 20, 4};
        default: return {};
    }
}

FilterStep make_step(Filter kind) {
    FilterStep step{.kind = kind};
    for (std::size_t i = 0; i < value_count(kind); ++i) step.value[i] = value_range(kind, i).standard;
    return step;
}

void sanitize(FilterChain& chain) {
    std::erase_if(chain, [](const FilterStep& s) { return s.kind <= Filter::Off || s.kind >= Filter::Count; });
    if (chain.size() > kMaxSteps) chain.resize(kMaxSteps);
    for (FilterStep& step : chain) {
        for (std::size_t i = 0; i < FilterStep::kValues; ++i) {
            if (i >= value_count(step.kind)) {
                step.value[i] = 0;
                continue;
            }
            const ValueRange range = value_range(step.kind, i);
            double& v = step.value[i];
            v = std::isnan(v) ? range.standard : std::clamp(v, range.low, range.high);
            if (range.choice) v = std::round(v);
        }
    }
}

std::string serialize(const FilterChain& chain) {
    std::string text;
    const auto put = [&text](auto value) {
        char buffer[32];
        const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
        text.append(buffer, result.ptr);
    };
    for (const FilterStep& step : chain) {
        if (!text.empty()) text += ';';
        put(static_cast<int>(step.kind));
        if (!step.on) text += '!';
        for (std::size_t i = 0; i < value_count(step.kind); ++i) {
            text += ':';
            put(step.value[i]);
        }
    }
    return text;
}

std::optional<FilterChain> parse_chain(std::string_view text) {
    FilterChain chain;
    const char* at = text.data();
    const char* const end = at + text.size();
    const auto take = [&](char c) {
        if (at == end || *at != c) return false;
        ++at;
        return true;
    };
    while (at != end) {
        if ((!chain.empty() && !take(';')) || chain.size() >= kMaxSteps) return std::nullopt;
        int kind = 0;
        const auto number = std::from_chars(at, end, kind);
        if (number.ec != std::errc() || kind <= 0 || kind >= kKinds) return std::nullopt;
        at = number.ptr;
        FilterStep step{.kind = static_cast<Filter>(kind)};
        step.on = !take('!');
        for (std::size_t i = 0; i < value_count(step.kind); ++i) {
            if (!take(':')) return std::nullopt;
            const ValueRange range = value_range(step.kind, i);
            const auto value = std::from_chars(at, end, step.value[i]);
            const double v = step.value[i];
            if (value.ec != std::errc() || !(v >= range.low && v <= range.high) || (range.choice && v != std::round(v))) {
                return std::nullopt;
            }
            at = value.ptr;
        }
        chain.push_back(step);
    }
    return chain;
}

FilterChain legacy_chain(int filter, int smoothing) {
    constexpr double kSeconds[] = {5, 10, 30, 60};
    if (filter <= 0 || filter > static_cast<int>(Filter::Kalman)) return {};
    const double seconds = kSeconds[std::clamp(smoothing, 0, 3)];
    FilterStep step = make_step(static_cast<Filter>(filter));
    if (step.kind != Filter::Kalman) step.value[0] = step.kind == Filter::Exponential ? seconds / 2 : seconds;
    return {step};
}

KalmanTuning tune_kalman(const History& history, Metric metric, const FilterChain& before) {
    const std::size_t n = history.size();
    const std::size_t begin = n > kTuningReadings ? n - kTuningReadings : 0;
    std::vector<double> t;
    t.reserve(n - begin);
    for (std::size_t i = begin; i < n; ++i) t.push_back(seconds_of(history[i]));
    return tune(t, filter_values(history, metric, {begin, n}, before));
}

std::vector<double> filter_values(const History& history, Metric metric, Span span, const FilterChain& chain) {
    const auto value = [&](std::size_t i) { return history[i].value(metric); };
    const auto time = [&](std::size_t i) { return seconds_of(history[i]); };
    std::vector<double> out(span.size(), kMissing);
    if (std::none_of(chain.begin(), chain.end(), [](const FilterStep& s) { return s.on; })) {
        for (std::size_t i = span.first; i < span.last; ++i) out[i - span.first] = value(i);
        return out;
    }
    // Readings i - 1 and i belong to the same run.
    const auto joined = [&](std::size_t i) {
        if (i == 0 || i >= history.size() || std::isnan(value(i - 1)) || std::isnan(value(i))) return false;
        // A step back in time (the PC's clock was set) starts afresh too: the
        // filters would turn it into infinite values.
        const double step = time(i) - time(i - 1);
        return step >= 0 && step <= kGapSeconds;
    };
    const std::vector<KalmanTuning> tunings = tunings_of(history, metric, chain);

    for (std::size_t i = span.first; i < span.last;) {
        if (std::isnan(value(i))) {
            ++i;
            continue;
        }
        std::size_t first = i, end = i + 1;
        while (joined(first)) --first;
        while (joined(end)) ++end;
        const std::size_t to = std::min(end, span.last);
        Signal s;
        if (end - first > 1) {
            s.dt = std::clamp((time(end - 1) - time(first)) / static_cast<double>(end - first - 1), 0.05, kGapSeconds);
        }
        // Only as much of the run as the steps look at.
        double around = 0;
        for (const FilterStep& step : chain) {
            if (step.on) around += reach(step, s.dt);
        }
        std::size_t low = i, high = to;
        while (low > first && time(i) - time(low - 1) <= around) --low;
        while (high < end && time(high) - time(to - 1) <= around) ++high;
        s.t.reserve(high - low);
        s.v.reserve(high - low);
        for (std::size_t j = low; j < high; ++j) {
            s.t.push_back(time(j));
            s.v.push_back(value(j));
        }
        for (std::size_t k = 0; k < chain.size(); ++k) {
            if (chain[k].on) apply(s, chain[k], tunings[k]);
        }
        for (std::size_t j = i; j < to; ++j) out[j - span.first] = s.v[j - low];
        i = to;
    }
    return out;
}

double filter_lag(const FilterStep& step, const KalmanTuning& tuning) {
    switch (step.kind) {
        case Filter::Average: return step.value[1] > 0 ? 0 : step.value[0] / 2;
        case Filter::Exponential: return step.value[0];
        case Filter::Kalman: {
            const double gain = steady_gain(step.value[0] > 0 ? step.value[1] : tuning.ratio, 1);
            return (1 - gain) / gain;
        }
        default: return 0;
    }
}

std::vector<double> step_response(const FilterChain& chain, const std::vector<KalmanTuning>& tunings,
                                  std::size_t readings, std::size_t at) {
    Signal s;
    for (std::size_t i = 0; i < readings; ++i) {
        s.t.push_back(static_cast<double>(i));
        s.v.push_back(i < at ? 0.0 : 1.0);
    }
    if (!readings) return s.v;
    for (std::size_t k = 0; k < chain.size(); ++k) {
        if (!chain[k].on) continue;
        // A step twenty times as high as the noise.
        KalmanTuning tuning = k < tunings.size() ? tunings[k] : KalmanTuning{};
        tuning.noise = 0.05 * 0.05;
        apply(s, chain[k], tuning);
    }
    return s.v;
}

}  // namespace um
