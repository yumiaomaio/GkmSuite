#pragma once

#include <d2d1.h>
#include <wrl/client.h>

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string_view>

namespace D2dUI {
using Microsoft::WRL::ComPtr;

namespace detail {

class SvgPathCursor {
public:
    explicit SvgPathCursor(std::string_view src) : src_(src) {}

    bool HasNextCommand() {
        SkipSeparators();
        return pos_ < src_.size();
    }

    bool PeekIsNumber() {
        SkipSeparators();
        if (pos_ >= src_.size()) return false;
        const char ch = src_[pos_];
        return std::isdigit(static_cast<unsigned char>(ch)) || ch == '+' || ch == '-' || ch == '.';
    }

    char NextCommand() {
        SkipSeparators();
        if (pos_ >= src_.size()) return '\0';
        return src_[pos_++];
    }

    bool NextFloat(float& out) {
        SkipSeparators();
        if (pos_ >= src_.size()) return false;

        const char* start = src_.data() + pos_;
        const char* endLimit = src_.data() + src_.size();
        char* endPtr = nullptr;

        char buf[64]{};
        size_t len = 0;
        const char* p = start;
        if (p < endLimit && (*p == '+' || *p == '-')) {
            buf[len++] = *p++;
        }
        bool seenDot = false;
        bool seenExp = false;
        while (p < endLimit && len + 1 < sizeof(buf)) {
            const char c = *p;
            if (std::isdigit(static_cast<unsigned char>(c))) {
                buf[len++] = c;
                ++p;
            } else if (c == '.' && !seenDot && !seenExp) {
                seenDot = true;
                buf[len++] = c;
                ++p;
            } else if ((c == 'e' || c == 'E') && !seenExp && len > 0) {
                seenExp = true;
                buf[len++] = c;
                ++p;
                if (p < endLimit && (*p == '+' || *p == '-') && len + 1 < sizeof(buf)) {
                    buf[len++] = *p++;
                }
            } else {
                break;
            }
        }
        if (len == 0) return false;
        buf[len] = '\0';
        out = std::strtof(buf, &endPtr);
        if (endPtr == buf) return false;
        pos_ += static_cast<size_t>(endPtr - buf);
        return true;
    }

    bool NextFlag(bool& out) {
        SkipSeparators();
        if (pos_ >= src_.size()) return false;
        const char ch = src_[pos_];
        if (ch == '0' || ch == '1') {
            out = (ch == '1');
            ++pos_;
            return true;
        }
        return false;
    }

private:
    void SkipSeparators() {
        while (pos_ < src_.size()) {
            const char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    std::string_view src_;
    size_t pos_ = 0;
};

inline void AddSvgArc(
    ID2D1GeometrySink* sink,
    D2D1_POINT_2F start,
    D2D1_POINT_2F end,
    float rx,
    float ry,
    float xAxisRotationDeg,
    bool largeArc,
    bool sweep)
{
    if (std::abs(start.x - end.x) < 1e-5f && std::abs(start.y - end.y) < 1e-5f) {
        return;
    }
    rx = std::abs(rx);
    ry = std::abs(ry);
    if (rx < 1e-5f || ry < 1e-5f) {
        sink->AddLine(end);
        return;
    }
    sink->AddArc(D2D1::ArcSegment(
        end,
        D2D1::SizeF(rx, ry),
        xAxisRotationDeg,
        sweep ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
        largeArc ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
}

} // namespace detail

inline ComPtr<ID2D1PathGeometry> CreateGeometryFromSvgPath(
    ID2D1Factory* factory,
    std::string_view pathData,
    float scaleX = 1.0f,
    float scaleY = 1.0f,
    float offsetX = 0.0f,
    float offsetY = 0.0f,
    D2D1_FILL_MODE fillMode = D2D1_FILL_MODE_WINDING)
{
    ComPtr<ID2D1PathGeometry> geo;
    if (!factory || FAILED(factory->CreatePathGeometry(&geo))) {
        return nullptr;
    }

    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink))) {
        return nullptr;
    }
    sink->SetFillMode(fillMode);

    auto xf = [&](D2D1_POINT_2F p) -> D2D1_POINT_2F {
        return D2D1::Point2F(p.x * scaleX + offsetX, p.y * scaleY + offsetY);
    };

    detail::SvgPathCursor cursor(pathData);
    D2D1_POINT_2F cur{0.0f, 0.0f};
    D2D1_POINT_2F subStart{0.0f, 0.0f};
    D2D1_POINT_2F lastCubicCtrl{0.0f, 0.0f};
    D2D1_POINT_2F lastQuadCtrl{0.0f, 0.0f};
    char prevCmd = '\0';
    bool figureOpen = false;

    auto closeFigureIfOpen = [&](D2D1_FIGURE_END endMode) {
        if (figureOpen) {
            sink->EndFigure(endMode);
            figureOpen = false;
        }
    };

    while (cursor.HasNextCommand()) {
        char cmd = cursor.NextCommand();
        if (std::isdigit(static_cast<unsigned char>(cmd)) || cmd == '+' || cmd == '-' || cmd == '.') {
            break;
        }

        const bool rel = std::islower(static_cast<unsigned char>(cmd)) != 0;
        const char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(cmd)));

        if (upper == 'Z') {
            closeFigureIfOpen(D2D1_FIGURE_END_CLOSED);
            cur = subStart;
            prevCmd = 'Z';
            continue;
        }

        bool firstParam = true;
        while (firstParam || cursor.PeekIsNumber()) {
            firstParam = false;
            if (upper == 'M') {
                float x = 0.0f, y = 0.0f;
                if (!cursor.NextFloat(x) || !cursor.NextFloat(y)) break;
                const D2D1_POINT_2F next = rel ? D2D1::Point2F(cur.x + x, cur.y + y) : D2D1::Point2F(x, y);
                if (!figureOpen || prevCmd != 'M') {
                    closeFigureIfOpen(D2D1_FIGURE_END_OPEN);
                    subStart = next;
                    cur = next;
                    sink->BeginFigure(xf(cur), D2D1_FIGURE_BEGIN_FILLED);
                    figureOpen = true;
                    prevCmd = 'M';
                } else {
                    cur = next;
                    sink->AddLine(xf(cur));
                }
                while (cursor.PeekIsNumber()) {
                    float lx = 0.0f, ly = 0.0f;
                    if (!cursor.NextFloat(lx) || !cursor.NextFloat(ly)) break;
                    cur = rel ? D2D1::Point2F(cur.x + lx, cur.y + ly) : D2D1::Point2F(lx, ly);
                    sink->AddLine(xf(cur));
                    prevCmd = 'L';
                }
                break;
            } else if (upper == 'L') {
                float x = 0.0f, y = 0.0f;
                if (!cursor.NextFloat(x) || !cursor.NextFloat(y)) break;
                cur = rel ? D2D1::Point2F(cur.x + x, cur.y + y) : D2D1::Point2F(x, y);
                if (!figureOpen) {
                    subStart = cur;
                    sink->BeginFigure(xf(cur), D2D1_FIGURE_BEGIN_FILLED);
                    figureOpen = true;
                } else {
                    sink->AddLine(xf(cur));
                }
                prevCmd = 'L';
            } else if (upper == 'H') {
                float x = 0.0f;
                if (!cursor.NextFloat(x)) break;
                cur.x = rel ? cur.x + x : x;
                if (figureOpen) sink->AddLine(xf(cur));
                prevCmd = 'H';
            } else if (upper == 'V') {
                float y = 0.0f;
                if (!cursor.NextFloat(y)) break;
                cur.y = rel ? cur.y + y : y;
                if (figureOpen) sink->AddLine(xf(cur));
                prevCmd = 'V';
            } else if (upper == 'C') {
                float x1 = 0, y1 = 0, x2 = 0, y2 = 0, x = 0, y = 0;
                if (!cursor.NextFloat(x1) || !cursor.NextFloat(y1) ||
                    !cursor.NextFloat(x2) || !cursor.NextFloat(y2) ||
                    !cursor.NextFloat(x) || !cursor.NextFloat(y)) break;
                const D2D1_POINT_2F p1 = rel ? D2D1::Point2F(cur.x + x1, cur.y + y1) : D2D1::Point2F(x1, y1);
                const D2D1_POINT_2F p2 = rel ? D2D1::Point2F(cur.x + x2, cur.y + y2) : D2D1::Point2F(x2, y2);
                const D2D1_POINT_2F p3 = rel ? D2D1::Point2F(cur.x + x, cur.y + y) : D2D1::Point2F(x, y);
                if (figureOpen) {
                    sink->AddBezier(D2D1::BezierSegment(xf(p1), xf(p2), xf(p3)));
                }
                lastCubicCtrl = p2;
                cur = p3;
                prevCmd = 'C';
            } else if (upper == 'S') {
                float x2 = 0, y2 = 0, x = 0, y = 0;
                if (!cursor.NextFloat(x2) || !cursor.NextFloat(y2) ||
                    !cursor.NextFloat(x) || !cursor.NextFloat(y)) break;
                const D2D1_POINT_2F p1 = (prevCmd == 'C' || prevCmd == 'S')
                    ? D2D1::Point2F(2.0f * cur.x - lastCubicCtrl.x, 2.0f * cur.y - lastCubicCtrl.y)
                    : cur;
                const D2D1_POINT_2F p2 = rel ? D2D1::Point2F(cur.x + x2, cur.y + y2) : D2D1::Point2F(x2, y2);
                const D2D1_POINT_2F p3 = rel ? D2D1::Point2F(cur.x + x, cur.y + y) : D2D1::Point2F(x, y);
                if (figureOpen) {
                    sink->AddBezier(D2D1::BezierSegment(xf(p1), xf(p2), xf(p3)));
                }
                lastCubicCtrl = p2;
                cur = p3;
                prevCmd = 'S';
            } else if (upper == 'Q') {
                float x1 = 0, y1 = 0, x = 0, y = 0;
                if (!cursor.NextFloat(x1) || !cursor.NextFloat(y1) ||
                    !cursor.NextFloat(x) || !cursor.NextFloat(y)) break;
                const D2D1_POINT_2F p1 = rel ? D2D1::Point2F(cur.x + x1, cur.y + y1) : D2D1::Point2F(x1, y1);
                const D2D1_POINT_2F p2 = rel ? D2D1::Point2F(cur.x + x, cur.y + y) : D2D1::Point2F(x, y);
                if (figureOpen) {
                    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(xf(p1), xf(p2)));
                }
                lastQuadCtrl = p1;
                cur = p2;
                prevCmd = 'Q';
            } else if (upper == 'T') {
                float x = 0, y = 0;
                if (!cursor.NextFloat(x) || !cursor.NextFloat(y)) break;
                const D2D1_POINT_2F p1 = (prevCmd == 'Q' || prevCmd == 'T')
                    ? D2D1::Point2F(2.0f * cur.x - lastQuadCtrl.x, 2.0f * cur.y - lastQuadCtrl.y)
                    : cur;
                const D2D1_POINT_2F p2 = rel ? D2D1::Point2F(cur.x + x, cur.y + y) : D2D1::Point2F(x, y);
                if (figureOpen) {
                    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(xf(p1), xf(p2)));
                }
                lastQuadCtrl = p1;
                cur = p2;
                prevCmd = 'T';
            } else if (upper == 'A') {
                float rx = 0, ry = 0, rot = 0, x = 0, y = 0;
                bool largeArc = false, sweep = false;
                if (!cursor.NextFloat(rx) || !cursor.NextFloat(ry) || !cursor.NextFloat(rot) ||
                    !cursor.NextFlag(largeArc) || !cursor.NextFlag(sweep) ||
                    !cursor.NextFloat(x) || !cursor.NextFloat(y)) break;
                const D2D1_POINT_2F next = rel ? D2D1::Point2F(cur.x + x, cur.y + y) : D2D1::Point2F(x, y);
                if (figureOpen) {
                    detail::AddSvgArc(
                        sink.Get(),
                        xf(cur),
                        xf(next),
                        rx * std::abs(scaleX),
                        ry * std::abs(scaleY),
                        rot,
                        largeArc,
                        sweep);
                }
                cur = next;
                prevCmd = 'A';
            } else {
                break;
            }
        }
    }

    closeFigureIfOpen(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) {
        return nullptr;
    }
    return geo;
}

} // namespace D2dUI
