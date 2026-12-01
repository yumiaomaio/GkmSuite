#pragma once

#include "view/common/svg_path.hpp"

#include <d2d1.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace D2dUI {
using Microsoft::WRL::ComPtr;

inline constexpr int kMorphSamples = 64;

class Spring {
public:
    double x = 0.0;
    double v = 0.0;
    double stiffness = 380.0;
    double damping = 28.0;
    double target = 0.0;

    void SnapTo(double val) {
        x = val;
        target = val;
        v = 0.0;
    }

    void AnimateTo(double nextTarget) {
        target = nextTarget;
        v = std::clamp(v, -14.0, 14.0);
    }

    bool Step(double dt) {
        constexpr double kSubStep = 1.0 / 240.0;
        const int steps = std::clamp(static_cast<int>(std::ceil(dt / kSubStep)), 1, 16);
        const double s = dt / steps;
        for (int i = 0; i < steps; ++i) {
            const double a = stiffness * (target - x) - damping * v;
            v += a * s;
            x += v * s;
        }
        const bool settled = std::abs(target - x) < 0.001 && std::abs(v) < 0.02;
        if (settled) {
            x = target;
            v = 0.0;
        }
        return settled;
    }
};

namespace morph_detail {

struct PointD {
    double x = 0.0;
    double y = 0.0;
};

using SampleBuffer = std::array<double, kMorphSamples * 2>;

struct PlanItem {
    PointD ca{};
    PointD cb{};
    double theta = 0.0;
    double lnSigma = 0.0;
    size_t srcIdx = 0;
    size_t dstIdx = 0;
    SampleBuffer ac{};
    SampleBuffer bt{};
};

inline SampleBuffer ResamplePolyline(const std::vector<D2D1_POINT_2F>& verts) {
    SampleBuffer pts{};
    if (verts.empty()) return pts;
    const int m = static_cast<int>(verts.size()) - 1;
    if (m <= 0) {
        for (int i = 0; i < kMorphSamples; ++i) {
            pts[2 * i] = verts[0].x;
            pts[2 * i + 1] = verts[0].y;
        }
        return pts;
    }

    if (m >= kMorphSamples) {
        std::vector<double> cum(verts.size(), 0.0);
        for (int k = 0; k < m; ++k) {
            const double dx = verts[k + 1].x - verts[k].x;
            const double dy = verts[k + 1].y - verts[k].y;
            cum[k + 1] = cum[k] + std::sqrt(dx * dx + dy * dy);
        }
        const double totalL = cum.back();
        if (totalL <= 0.0) {
            for (int i = 0; i < kMorphSamples; ++i) {
                pts[2 * i] = verts[0].x;
                pts[2 * i + 1] = verts[0].y;
            }
            return pts;
        }
        size_t seg = 0;
        for (int i = 0; i < kMorphSamples; ++i) {
            const double target = totalL * static_cast<double>(i) / static_cast<double>(kMorphSamples - 1);
            while (seg + 1 < cum.size() - 1 && cum[seg + 1] < target) {
                ++seg;
            }
            const double segLen = cum[seg + 1] - cum[seg];
            const double t = segLen > 0.0 ? std::clamp((target - cum[seg]) / segLen, 0.0, 1.0) : 0.0;
            pts[2 * i] = verts[seg].x + (verts[seg + 1].x - verts[seg].x) * t;
            pts[2 * i + 1] = verts[seg].y + (verts[seg + 1].y - verts[seg].y) * t;
        }
        return pts;
    }

    std::vector<double> lens(m, 0.0);
    double totalL = 0.0;
    for (int k = 0; k < m; ++k) {
        const double dx = verts[k + 1].x - verts[k].x;
        const double dy = verts[k + 1].y - verts[k].y;
        lens[k] = std::sqrt(dx * dx + dy * dy);
        totalL += lens[k];
    }

    std::vector<double> ideal(m, 0.0);
    std::vector<int> counts(m, 1);
    int sum = 0;
    for (int k = 0; k < m; ++k) {
        ideal[k] = (kMorphSamples - 1) * lens[k] / (totalL > 0.0 ? totalL : 1.0);
        counts[k] = std::max(1, static_cast<int>(std::floor(ideal[k])));
        sum += counts[k];
    }

    int r = kMorphSamples - 1 - sum;
    if (r > 0) {
        std::vector<std::pair<double, int>> order;
        order.reserve(m);
        for (int k = 0; k < m; ++k) {
            order.emplace_back(ideal[k] - std::floor(ideal[k]), k);
        }
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) {
            return a.first > b.first;
        });
        for (int j = 0; j < r; ++j) {
            counts[order[j % m].second]++;
        }
    }
    while (r < 0) {
        int bestIdx = 0;
        for (int i = 1; i < m; ++i) {
            if (counts[i] > counts[bestIdx]) bestIdx = i;
        }
        if (counts[bestIdx] <= 1) break;
        counts[bestIdx]--;
        r++;
    }

    int idx = 0;
    for (int k = 0; k < m; ++k) {
        const double x0 = verts[k].x;
        const double y0 = verts[k].y;
        const double x1 = verts[k + 1].x;
        const double y1 = verts[k + 1].y;
        for (int j = 0; j < counts[k]; ++j) {
            const double t = static_cast<double>(j) / counts[k];
            pts[idx * 2] = x0 + (x1 - x0) * t;
            pts[idx * 2 + 1] = y0 + (y1 - y0) * t;
            idx++;
        }
    }
    pts[idx * 2] = verts[m].x;
    pts[idx * 2 + 1] = verts[m].y;
    return pts;
}

inline PointD ComputeCentroid(const SampleBuffer& pts) {
    double sx = 0.0, sy = 0.0;
    for (int i = 0; i < kMorphSamples; ++i) {
        sx += pts[2 * i];
        sy += pts[2 * i + 1];
    }
    return {sx / kMorphSamples, sy / kMorphSamples};
}

inline SampleBuffer ReverseSamples(const SampleBuffer& pts) {
    SampleBuffer r{};
    for (int i = 0; i < kMorphSamples; ++i) {
        r[2 * i] = pts[2 * (kMorphSamples - 1 - i)];
        r[2 * i + 1] = pts[2 * (kMorphSamples - 1 - i) + 1];
    }
    return r;
}

inline double PolylineLength(const SampleBuffer& p) {
    double len = 0.0;
    for (int i = 1; i < kMorphSamples; ++i) {
        const double dx = p[2 * i] - p[2 * i - 2];
        const double dy = p[2 * i + 1] - p[2 * i - 1];
        len += std::sqrt(dx * dx + dy * dy);
    }
    return len;
}

inline double PairCost(const SampleBuffer& a, const SampleBuffer& b) {
    const PointD ca = ComputeCentroid(a);
    const PointD cb = ComputeCentroid(b);
    const double dist = std::hypot(ca.x - cb.x, ca.y - cb.y);
    const double dL = std::abs(PolylineLength(a) - PolylineLength(b));
    return dist + 0.35 * dL;
}

struct ProcrustesRes {
    double theta = 0.0;
    double sigma = 1.0;
    double res = 0.0;
};

inline ProcrustesRes ProcrustesAlign(
    const SampleBuffer& a,
    const SampleBuffer& b,
    PointD ca,
    PointD cb)
{
    double sxx = 0, sxy = 0, syx = 0, syy = 0, na = 0, nb = 0;
    for (int i = 0; i < kMorphSamples; ++i) {
        const double ax = a[2 * i] - ca.x;
        const double ay = a[2 * i + 1] - ca.y;
        const double bx = b[2 * i] - cb.x;
        const double by = b[2 * i + 1] - cb.y;
        sxx += ax * bx;
        syy += ay * by;
        sxy += ax * by;
        syx += ay * bx;
        na += ax * ax + ay * ay;
        nb += bx * bx + by * by;
    }
    const double theta = std::atan2(sxy - syx, sxx + syy);
    const double num = std::cos(theta) * (sxx + syy) + std::sin(theta) * (sxy - syx);
    const double sigma = na > 1e-12 ? std::max(1e-6, num / na) : 1.0;
    const double res2 = std::max(0.0, sigma * sigma * na - 2.0 * sigma * num + nb);
    const double res = nb > 1e-12 ? std::sqrt(res2 / nb) : 0.0;
    return {theta, sigma, res};
}

inline PlanItem BuildPairItem(
    const SampleBuffer& a,
    const SampleBuffer& b,
    size_t srcIdx = 0,
    size_t dstIdx = 0)
{
    const PointD ca = ComputeCentroid(a);
    const PointD cb = ComputeCentroid(b);
    const auto bRev = ReverseSamples(b);

    const auto pf = ProcrustesAlign(a, b, ca, cb);
    const auto pr = ProcrustesAlign(a, bRev, ca, cb);

    constexpr double kLambda = 0.05;
    constexpr double kPi = 3.14159265358979323846;
    const double scoreF = pf.res + (kLambda * std::abs(pf.theta)) / kPi;
    const double scoreR = pr.res + (kLambda * std::abs(pr.theta)) / kPi;

    const bool useRev = scoreR < scoreF;
    const auto best = useRev ? pr : pf;
    const auto& bestB = useRev ? bRev : b;

    PlanItem item;
    item.ca = ca;
    item.cb = cb;
    item.theta = best.theta;
    item.lnSigma = std::log(best.sigma);
    item.srcIdx = srcIdx;
    item.dstIdx = dstIdx;

    const double cosA = std::cos(-best.theta);
    const double sinA = std::sin(-best.theta);
    for (int j = 0; j < kMorphSamples; ++j) {
        item.ac[2 * j] = a[2 * j] - ca.x;
        item.ac[2 * j + 1] = a[2 * j + 1] - ca.y;

        const double bx = bestB[2 * j] - cb.x;
        const double by = bestB[2 * j + 1] - cb.y;
        item.bt[2 * j] = (bx * cosA - by * sinA) / best.sigma;
        item.bt[2 * j + 1] = (bx * sinA + by * cosA) / best.sigma;
    }
    return item;
}

inline std::vector<PlanItem> BuildMorphPlan(
    const std::vector<SampleBuffer>& srcSubs,
    const std::vector<SampleBuffer>& dstSubs)
{
    std::vector<PlanItem> plan;
    if (srcSubs.empty() || dstSubs.empty()) return plan;

    const size_t p = srcSubs.size();
    const size_t q = dstSubs.size();
    std::vector<std::pair<size_t, size_t>> pairs;

    if (p == q) {
        std::vector<bool> usedDst(q, false);
        for (size_t i = 0; i < p; ++i) {
            size_t bestJ = i;
            double minCost = (std::numeric_limits<double>::max)();
            bool found = false;
            for (size_t j = 0; j < q; ++j) {
                if (usedDst[j]) continue;
                const double cost = PairCost(srcSubs[i], dstSubs[j]);
                if (cost < minCost) {
                    minCost = cost;
                    bestJ = j;
                    found = true;
                }
            }
            if (found) usedDst[bestJ] = true;
            pairs.emplace_back(i, bestJ);
        }
    } else if (p > q) {
        for (size_t i = 0; i < p; ++i) {
            size_t bestJ = 0;
            double minCost = (std::numeric_limits<double>::max)();
            for (size_t j = 0; j < q; ++j) {
                const double cost = PairCost(srcSubs[i], dstSubs[j]);
                if (cost < minCost) {
                    minCost = cost;
                    bestJ = j;
                }
            }
            pairs.emplace_back(i, bestJ);
        }
    } else {
        for (size_t j = 0; j < q; ++j) {
            size_t bestI = 0;
            double minCost = (std::numeric_limits<double>::max)();
            for (size_t i = 0; i < p; ++i) {
                const double cost = PairCost(srcSubs[i], dstSubs[j]);
                if (cost < minCost) {
                    minCost = cost;
                    bestI = i;
                }
            }
            pairs.emplace_back(bestI, j);
        }
    }

    plan.reserve(pairs.size());
    for (const auto& [si, di] : pairs) {
        plan.push_back(BuildPairItem(srcSubs[si], dstSubs[di], si, di));
    }
    return plan;
}

inline void InterpPolar(
    const std::vector<PlanItem>& plan,
    double t,
    std::vector<SampleBuffer>& outBuffers)
{
    outBuffers.resize(plan.size());
    for (size_t k = 0; k < plan.size(); ++k) {
        const auto& it = plan[k];
        auto& out = outBuffers[k];
        const double cx = it.ca.x + (it.cb.x - it.ca.x) * t;
        const double cy = it.ca.y + (it.cb.y - it.ca.y) * t;
        const double s = std::exp(it.lnSigma * t);
        const double ang = it.theta * t;
        const double cosA = std::cos(ang) * s;
        const double sinA = std::sin(ang) * s;

        for (int i = 0; i < kMorphSamples; ++i) {
            const double px = it.ac[2 * i] + (it.bt[2 * i] - it.ac[2 * i]) * t;
            const double py = it.ac[2 * i + 1] + (it.bt[2 * i + 1] - it.ac[2 * i + 1]) * t;
            out[2 * i] = cx + px * cosA - py * sinA;
            out[2 * i + 1] = cy + px * sinA + py * cosA;
        }
    }
}

class FlattenCollectSink final : public ID2D1SimplifiedGeometrySink {
public:
    float scale = 1.0f;
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    std::vector<SampleBuffer> subpaths;

    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ID2D1SimplifiedGeometrySink)) {
            *ppv = this;
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    void STDMETHODCALLTYPE SetFillMode(D2D1_FILL_MODE) noexcept override {}
    void STDMETHODCALLTYPE SetSegmentFlags(D2D1_PATH_SEGMENT) noexcept override {}

    void STDMETHODCALLTYPE BeginFigure(D2D1_POINT_2F startPoint, D2D1_FIGURE_BEGIN) noexcept override {
        current_.clear();
        current_.push_back(Transform(startPoint));
        inFigure_ = true;
    }

    void STDMETHODCALLTYPE AddLines(const D2D1_POINT_2F* points, UINT32 pointsCount) noexcept override {
        if (!inFigure_ || !points) return;
        for (UINT32 i = 0; i < pointsCount; ++i) {
            current_.push_back(Transform(points[i]));
        }
    }

    void STDMETHODCALLTYPE AddBeziers(const D2D1_BEZIER_SEGMENT*, UINT32) noexcept override {}

    void STDMETHODCALLTYPE EndFigure(D2D1_FIGURE_END figureEnd) noexcept override {
        if (!inFigure_) return;
        inFigure_ = false;
        if (figureEnd == D2D1_FIGURE_END_CLOSED && current_.size() > 1) {
            current_.push_back(current_.front());
        }
        if (current_.size() >= 2) {
            subpaths.push_back(ResamplePolyline(current_));
        }
        current_.clear();
    }

    HRESULT STDMETHODCALLTYPE Close() noexcept override { return S_OK; }

private:
    D2D1_POINT_2F Transform(D2D1_POINT_2F p) const {
        return D2D1::Point2F(p.x * scale + offsetX, p.y * scale + offsetY);
    }

    std::vector<D2D1_POINT_2F> current_;
    bool inFigure_ = false;
};

inline std::vector<SampleBuffer> ExtractSvgSubpaths(
    ID2D1Factory* factory,
    std::string_view svgD,
    float targetGrid = 24.0f,
    bool fitToGrid = false)
{
    if (!factory || svgD.empty()) return {};
    auto geo = CreateGeometryFromSvgPath(factory, svgD);
    if (!geo) return {};

    FlattenCollectSink sink;
    if (fitToGrid) {
        D2D1_RECT_F bounds{};
        if (SUCCEEDED(geo->GetBounds(nullptr, &bounds))) {
            const float bw = bounds.right - bounds.left;
            const float bh = bounds.bottom - bounds.top;
            const float maxDim = std::max(bw, bh);
            const float sc = (maxDim > 0.0f && std::abs(maxDim - targetGrid) > 0.01f) ? (targetGrid / maxDim) : 1.0f;
            sink.scale = sc;
            sink.offsetX = (targetGrid - bw * sc) * 0.5f - bounds.left * sc;
            sink.offsetY = (targetGrid - bh * sc) * 0.5f - bounds.top * sc;
        }
    }

    if (FAILED(geo->Simplify(D2D1_GEOMETRY_SIMPLIFICATION_OPTION_LINES, nullptr, 0.05f, &sink))) {
        return {};
    }
    return std::move(sink.subpaths);
}

inline void AddOpenSampleFigure(
    ID2D1GeometrySink* sink,
    const SampleBuffer& buf,
    int pointCount)
{
    if (!sink || pointCount <= 0) return;
    sink->BeginFigure(D2D1::Point2F(static_cast<float>(buf[0]), static_cast<float>(buf[1])), D2D1_FIGURE_BEGIN_HOLLOW);
    for (int i = 1; i < pointCount; ++i) {
        sink->AddLine(D2D1::Point2F(static_cast<float>(buf[2 * i]), static_cast<float>(buf[2 * i + 1])));
    }
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
}

} // namespace morph_detail

class SvgMorph {
public:
    bool InitPair(
        ID2D1Factory* factory,
        std::string_view svgA,
        std::string_view svgB,
        double stiffness = 400.0,
        double damping = 28.0,
        bool fitToGrid = false)
    {
        if (!factory) return false;
        spring_.stiffness = stiffness;
        spring_.damping = damping;
        fitToGrid_ = fitToGrid;

        canonicalA_ = CreateGeometryFromSvgPath(factory, svgA);
        canonicalB_ = CreateGeometryFromSvgPath(factory, svgB);
        samplesA_ = morph_detail::ExtractSvgSubpaths(factory, svgA, 24.0f, fitToGrid);
        samplesB_ = morph_detail::ExtractSvgSubpaths(factory, svgB, 24.0f, fitToGrid);
        plan_ = morph_detail::BuildMorphPlan(samplesA_, samplesB_);
        buffers_.resize(plan_.size());

        svgA_ = std::string(svgA);
        svgB_ = std::string(svgB);
        mode_ = Mode::Morph;
        resting_ = true;
        stateB_ = false;
        spring_.SnapTo(0.0);
        if (!plan_.empty()) {
            morph_detail::InterpPolar(plan_, 0.0, buffers_);
        }
        return canonicalA_ != nullptr && canonicalB_ != nullptr && !plan_.empty();
    }

    void SnapTarget(bool stateB) {
        stateB_ = stateB;
        resting_ = true;
        mode_ = Mode::Morph;
        spring_.SnapTo(stateB ? 1.0 : 0.0);
        if (!plan_.empty()) {
            morph_detail::InterpPolar(plan_, spring_.x, buffers_);
        }
    }

    void SetTarget(bool stateB) {
        if (stateB_ == stateB && resting_) return;
        stateB_ = stateB;
        mode_ = Mode::Morph;
        if (!plan_.empty()) {
            resting_ = false;
            spring_.AnimateTo(stateB ? 1.0 : 0.0);
        } else {
            resting_ = true;
            spring_.SnapTo(stateB ? 1.0 : 0.0);
        }
    }

    void PlayStrokeDraw(ID2D1Factory* factory, std::string_view svg, bool fitToGrid = false) {
        if (!factory || svg.empty()) return;
        fitToGrid_ = fitToGrid;
        drawSamples_ = morph_detail::ExtractSvgSubpaths(factory, svg, 24.0f, fitToGrid);
        if (drawSamples_.empty()) return;

        canonicalB_ = CreateGeometryFromSvgPath(factory, svg);
        canonicalA_ = canonicalB_;
        svgA_ = std::string(svg);
        svgB_ = svgA_;
        curSamples_ = drawSamples_;
        stateB_ = true;
        mode_ = Mode::StrokeDraw;
        resting_ = false;
        spring_.SnapTo(0.0);
        spring_.AnimateTo(1.0);
    }

    void MorphTo(ID2D1Factory* factory, std::string_view nextSvg, bool fitToGrid = false) {
        if (!factory || nextSvg.empty()) return;
        if (curSamples_.empty()) {
            PlayStrokeDraw(factory, nextSvg, fitToGrid);
            return;
        }
        if (svgB_ == nextSvg && resting_) return;

        fitToGrid_ = fitToGrid;
        const std::vector<morph_detail::SampleBuffer> srcSamples =
            (!resting_ && mode_ == Mode::Morph && !buffers_.empty()) ? buffers_ : curSamples_;
        auto dstSamples = morph_detail::ExtractSvgSubpaths(factory, nextSvg, 24.0f, fitToGrid);
        if (dstSamples.empty()) return;

        canonicalA_ = canonicalB_;
        canonicalB_ = CreateGeometryFromSvgPath(factory, nextSvg);
        svgA_ = svgB_;
        svgB_ = std::string(nextSvg);
        samplesA_ = srcSamples;
        samplesB_ = dstSamples;
        curSamples_ = std::move(dstSamples);

        plan_ = morph_detail::BuildMorphPlan(samplesA_, samplesB_);
        buffers_.resize(plan_.size());
        mode_ = Mode::Morph;
        resting_ = false;
        stateB_ = true;
        spring_.SnapTo(0.0);
        spring_.AnimateTo(1.0);
        if (!plan_.empty()) {
            morph_detail::InterpPolar(plan_, 0.0, buffers_);
        }
    }

    bool Step(double dt) {
        if (resting_) return false;
        if (mode_ == Mode::Morph && plan_.empty()) {
            resting_ = true;
            return false;
        }
        if (mode_ == Mode::StrokeDraw && drawSamples_.empty()) {
            resting_ = true;
            mode_ = Mode::Morph;
            return false;
        }

        const bool settled = spring_.Step(dt);
        if (settled) {
            resting_ = true;
            mode_ = Mode::Morph;
            if (!plan_.empty()) {
                morph_detail::InterpPolar(plan_, spring_.x, buffers_);
            }
            return false;
        }

        if (mode_ == Mode::Morph && !plan_.empty()) {
            morph_detail::InterpPolar(plan_, spring_.x, buffers_);
        }
        return true;
    }

    bool IsResting() const { return resting_; }
    bool IsStateB() const { return stateB_; }
    double Progress() const { return spring_.x; }
    Spring& SpringState() { return spring_; }
    const Spring& SpringState() const { return spring_; }

    ID2D1PathGeometry* RestingGeometry() const {
        return (stateB_ || spring_.x >= 0.999) ? canonicalB_.Get() : canonicalA_.Get();
    }

    ComPtr<ID2D1PathGeometry> BuildCombinedGeometry(ID2D1Factory* factory) const {
        if (!factory) return nullptr;
        if (resting_) return (stateB_ || spring_.x >= 0.999) ? canonicalB_ : canonicalA_;

        ComPtr<ID2D1PathGeometry> geo;
        if (FAILED(factory->CreatePathGeometry(&geo))) return nullptr;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(geo->Open(&sink))) return nullptr;

        if (mode_ == Mode::StrokeDraw) {
            const double t = std::clamp(spring_.x, 0.0, 1.0);
            if (t >= 0.001) {
                for (const auto& buf : drawSamples_) {
                    AddStrokeDrawFigure(sink.Get(), buf, t);
                }
            }
        } else {
            for (const auto& buf : buffers_) {
                morph_detail::AddOpenSampleFigure(sink.Get(), buf, kMorphSamples);
            }
        }

        if (FAILED(sink->Close())) return nullptr;
        return geo;
    }

    size_t SubpathCount() const {
        return (mode_ == Mode::StrokeDraw) ? drawSamples_.size() : buffers_.size();
    }

    size_t SubpathDestIndex(size_t idx) const {
        if (mode_ == Mode::StrokeDraw) return idx;
        return idx < plan_.size() ? plan_[idx].dstIdx : idx;
    }

    ComPtr<ID2D1PathGeometry> BuildSubpathGeometry(ID2D1Factory* factory, size_t idx) const {
        if (!factory) return nullptr;
        ComPtr<ID2D1PathGeometry> geo;
        if (FAILED(factory->CreatePathGeometry(&geo))) return nullptr;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(geo->Open(&sink))) return nullptr;

        if (mode_ == Mode::StrokeDraw) {
            if (idx < drawSamples_.size()) {
                const double t = std::clamp(spring_.x, 0.0, 1.0);
                if (t >= 0.001) {
                    AddStrokeDrawFigure(sink.Get(), drawSamples_[idx], t);
                }
            }
        } else if (idx < buffers_.size()) {
            morph_detail::AddOpenSampleFigure(sink.Get(), buffers_[idx], kMorphSamples);
        }

        if (FAILED(sink->Close())) return nullptr;
        return geo;
    }

private:
    enum class Mode { Morph, StrokeDraw };

    static void AddStrokeDrawFigure(ID2D1GeometrySink* sink, const morph_detail::SampleBuffer& buf, double t) {
        const double f = t * static_cast<double>(kMorphSamples - 1);
        const int count = static_cast<int>(std::floor(f));
        const double frac = f - static_cast<double>(count);

        sink->BeginFigure(D2D1::Point2F(static_cast<float>(buf[0]), static_cast<float>(buf[1])), D2D1_FIGURE_BEGIN_HOLLOW);
        for (int i = 1; i <= count && i < kMorphSamples; ++i) {
            sink->AddLine(D2D1::Point2F(static_cast<float>(buf[2 * i]), static_cast<float>(buf[2 * i + 1])));
        }
        if (count + 1 < kMorphSamples && frac > 0.001) {
            const double x = buf[2 * count] + (buf[2 * (count + 1)] - buf[2 * count]) * frac;
            const double y = buf[2 * count + 1] + (buf[2 * (count + 1) + 1] - buf[2 * count + 1]) * frac;
            sink->AddLine(D2D1::Point2F(static_cast<float>(x), static_cast<float>(y)));
        }
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
    }

    Mode mode_ = Mode::Morph;
    bool fitToGrid_ = false;
    bool resting_ = true;
    bool stateB_ = false;
    Spring spring_{};

    std::string svgA_;
    std::string svgB_;
    ComPtr<ID2D1PathGeometry> canonicalA_;
    ComPtr<ID2D1PathGeometry> canonicalB_;
    std::vector<morph_detail::SampleBuffer> samplesA_;
    std::vector<morph_detail::SampleBuffer> samplesB_;
    std::vector<morph_detail::SampleBuffer> curSamples_;
    std::vector<morph_detail::SampleBuffer> drawSamples_;
    std::vector<morph_detail::PlanItem> plan_;
    std::vector<morph_detail::SampleBuffer> buffers_;
};

class PlayPauseMorph {
public:
    static constexpr int kSamples = kMorphSamples;

    PlayPauseMorph() {
        const std::vector<D2D1_POINT_2F> playPoly = {
            {4.0f * 1.2f, 3.0f * 1.2f},
            {17.0f * 1.2f, 10.0f * 1.2f},
            {4.0f * 1.2f, 17.0f * 1.2f},
            {4.0f * 1.2f, 3.0f * 1.2f},
        };
        const std::vector<D2D1_POINT_2F> pauseBarLeft = {
            {5.0f * 1.2f, 3.0f * 1.2f},
            {8.5f * 1.2f, 3.0f * 1.2f},
            {8.5f * 1.2f, 17.0f * 1.2f},
            {5.0f * 1.2f, 17.0f * 1.2f},
            {5.0f * 1.2f, 3.0f * 1.2f},
        };
        const std::vector<D2D1_POINT_2F> pauseBarRight = {
            {11.5f * 1.2f, 3.0f * 1.2f},
            {15.0f * 1.2f, 3.0f * 1.2f},
            {15.0f * 1.2f, 17.0f * 1.2f},
            {11.5f * 1.2f, 17.0f * 1.2f},
            {11.5f * 1.2f, 3.0f * 1.2f},
        };

        auto playResampled = morph_detail::ResamplePolyline(playPoly);
        auto pauseLResampled = morph_detail::ResamplePolyline(pauseBarLeft);
        auto pauseRResampled = morph_detail::ResamplePolyline(pauseBarRight);

        items_.push_back(morph_detail::BuildPairItem(playResampled, pauseLResampled));
        items_.push_back(morph_detail::BuildPairItem(playResampled, pauseRResampled));
    }

    ComPtr<ID2D1PathGeometry> BuildGeometry(
        ID2D1Factory* factory,
        double t,
        float scale,
        float offsetX,
        float offsetY) const
    {
        if (!factory) return nullptr;
        const double clampedT = std::clamp(t, 0.0, 1.5);

        ComPtr<ID2D1PathGeometry> geo;
        if (FAILED(factory->CreatePathGeometry(&geo))) return nullptr;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(geo->Open(&sink))) return nullptr;
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);

        for (const auto& it : items_) {
            const double cx = it.ca.x + (it.cb.x - it.ca.x) * clampedT;
            const double cy = it.ca.y + (it.cb.y - it.ca.y) * clampedT;
            const double s = std::exp(it.lnSigma * clampedT);
            const double ang = it.theta * clampedT;
            const double cosA = std::cos(ang) * s;
            const double sinA = std::sin(ang) * s;

            for (int i = 0; i < kSamples; ++i) {
                const double px = it.ac[2 * i] + (it.bt[2 * i] - it.ac[2 * i]) * clampedT;
                const double py = it.ac[2 * i + 1] + (it.bt[2 * i + 1] - it.ac[2 * i + 1]) * clampedT;
                const float x = static_cast<float>(cx + px * cosA - py * sinA) * scale + offsetX;
                const float y = static_cast<float>(cy + px * sinA + py * cosA) * scale + offsetY;
                if (i == 0) {
                    sink->BeginFigure(D2D1::Point2F(x, y), D2D1_FIGURE_BEGIN_FILLED);
                } else {
                    sink->AddLine(D2D1::Point2F(x, y));
                }
            }
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        }

        if (FAILED(sink->Close())) return nullptr;
        return geo;
    }

private:
    std::vector<morph_detail::PlanItem> items_;
};

} // namespace D2dUI
