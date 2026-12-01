#pragma once

#include <d2d1.h>
#include <d2d1helper.h>
#include <wrl/client.h>

#include <initializer_list>
#include <vector>

namespace D2dDialogUtils
{
using Microsoft::WRL::ComPtr;
inline D2D1_COLOR_F Color(uint32_t rgb, float alpha = 1.0f)
{
    return D2D1::ColorF(rgb, alpha);
}

inline bool Contains(D2D1_RECT_F r, D2D1_POINT_2F p)
{
    return p.x >= r.left && p.x <= r.right && p.y >= r.top && p.y <= r.bottom;
}

struct GradientStop
{
    float pos;
    D2D1_COLOR_F color;
};

inline ComPtr<ID2D1LinearGradientBrush> CreateLinearGradient(
    ID2D1RenderTarget* rt,
    D2D1_POINT_2F from,
    D2D1_POINT_2F to,
    std::initializer_list<GradientStop> stops)
{
    ComPtr<ID2D1GradientStopCollection> collection;
    std::vector<D2D1_GRADIENT_STOP> raw;
    raw.reserve(stops.size());
    for (const auto& s : stops)
        raw.push_back({s.pos, s.color});

    rt->CreateGradientStopCollection(raw.data(), static_cast<UINT32>(raw.size()), &collection);

    ComPtr<ID2D1LinearGradientBrush> brush;
    rt->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(from, to), collection.Get(), &brush);
    return brush;
}
}
