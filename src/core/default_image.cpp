// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "core/default_image.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

#include <QImage>
#include <QPainter>
#include <QString>

namespace wup {

namespace {

void rrect(uint8_t* img, int cx, int cy, int hw, int hh, int r, const uint8_t c[3]) {
    for (int y = cy - hh; y <= cy + hh; ++y) {
        if (y < 0 || y >= kVideoHeight) continue;
        for (int x = cx - hw; x <= cx + hw; ++x) {
            if (x < 0 || x >= kVideoWidth) continue;
            int dx = std::abs(x - cx) - (hw - r);
            int dy = std::abs(y - cy) - (hh - r);
            if (dx < 0) dx = 0;
            if (dy < 0) dy = 0;
            if (dx * dx + dy * dy <= r * r) {
                uint8_t* p = img + (static_cast<size_t>(y) * kVideoWidth + static_cast<size_t>(x)) * 4;
                p[0] = c[0];
                p[1] = c[1];
                p[2] = c[2];
                p[3] = 255;
            }
        }
    }
}

void disc(uint8_t* img, int cx, int cy, int r, const uint8_t c[3]) {
    rrect(img, cx, cy, r, r, r, c);
}

bool ends_with_ci(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    const size_t off = s.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        char a = s[off + i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

} // namespace

void draw_default_gamepad_image(std::vector<uint8_t>& out_rgba) {
    out_rgba.resize(kFrameBytes);
    uint8_t* img = out_rgba.data();

    static constexpr uint8_t bg[3]     = {22, 24, 30};
    static constexpr uint8_t body[3]   = {58, 62, 74};
    static constexpr uint8_t screen[3] = {14, 16, 20};
    static constexpr uint8_t dark[3]   = {36, 38, 46};
    static constexpr uint8_t light[3]  = {150, 154, 168};

    for (size_t i = 0; i < static_cast<size_t>(kVideoWidth) * kVideoHeight; ++i) {
        img[i * 4 + 0] = bg[0];
        img[i * 4 + 1] = bg[1];
        img[i * 4 + 2] = bg[2];
        img[i * 4 + 3] = 255;
    }
    rrect(img, 427, 250, 340, 190, 90, body);
    rrect(img, 427, 235, 190, 110, 14, screen);
    disc(img, 120, 150, 44, dark);
    disc(img, 120, 150, 28, light);
    rrect(img, 120, 300, 16, 44, 4, dark);
    rrect(img, 120, 300, 44, 16, 4, dark);
    disc(img, 734, 150, 44, dark);
    disc(img, 734, 150, 28, light);
    disc(img, 734 + 34, 300, 18, light);
    disc(img, 734 - 34, 300, 18, light);
    disc(img, 734, 300 - 34, 18, light);
    disc(img, 734, 300 + 34, 18, light);
    disc(img, 427, 395, 9, light);
}

bool load_static_image_rgba(const std::string& path, std::vector<uint8_t>& out_rgba, std::string& error) {
    if (path.empty()) return false;

    if (ends_with_ci(path, ".rgba")) {
        std::ifstream f(path, std::ios::binary);
        if (!f) {
            error = "No se pudo abrir " + path;
            return false;
        }
        out_rgba.resize(kFrameBytes);
        f.read(reinterpret_cast<char*>(out_rgba.data()), static_cast<std::streamsize>(kFrameBytes));
        if (static_cast<size_t>(f.gcount()) != kFrameBytes) {
            error = path + ": no es un RGBA crudo de 854x480";
            return false;
        }
        return true;
    }

    QImage src(QString::fromUtf8(path.c_str()));
    if (src.isNull()) {
        error = "No se pudo decodificar la imagen: " + path;
        return false;
    }

    QImage canvas(kVideoWidth, kVideoHeight, QImage::Format_RGBA8888);
    canvas.fill(Qt::black);
    QImage scaled = src.scaled(kVideoWidth, kVideoHeight, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPainter p(&canvas);
    const int x = (kVideoWidth - scaled.width()) / 2;
    const int y = (kVideoHeight - scaled.height()) / 2;
    p.drawImage(x, y, scaled);
    p.end();

    out_rgba.resize(kFrameBytes);
    for (int row = 0; row < kVideoHeight; ++row) {
        std::memcpy(out_rgba.data() + static_cast<size_t>(row) * kVideoWidth * 4,
                    canvas.constScanLine(row),
                    static_cast<size_t>(kVideoWidth) * 4);
    }
    return true;
}

} // namespace wup
