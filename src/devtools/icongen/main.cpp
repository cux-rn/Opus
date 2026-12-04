// SPDX-License-Identifier: GPL-3.0-or-later
// opus-icongen: renders an SVG into a multi-size Windows .ico (PNG-compressed entries).
//   opus-icongen <in.svg> <out.ico>
// Regenerate resources/brand/opus.ico whenever resources/brand/opus-app-icon.svg changes.
#include <QBuffer>
#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QRegularExpression>
#include <QSvgRenderer>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace {

// Sizes Windows asks for: shell views (16-48), high-DPI taskbar and Start (64-256).
constexpr int kSizes[] = {16, 20, 24, 32, 40, 48, 64, 96, 128, 256};

/// Hairlines vanish at shell-icon sizes: thicken every stroke for small renders (the shapes stay
/// the same). 1x from 48 px up, 2.5x at 16 px.
QByteArray strokesScaled(const QByteArray& svg, int size) {
    const double factor = std::clamp(48.0 / size, 1.0, 2.5);
    QString text = QString::fromUtf8(svg);
    static const QRegularExpression stroke(QStringLiteral("stroke-width=\"([0-9.]+)\""));
    QString out;
    qsizetype last = 0;
    for (auto it = stroke.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        out += text.mid(last, m.capturedStart() - last);
        out += QStringLiteral("stroke-width=\"%1\"").arg(m.captured(1).toDouble() * factor);
        last = m.capturedEnd();
    }
    out += text.mid(last);
    return out.toUtf8();
}

QByteArray renderPng(const QByteArray& source, int size) {
    QSvgRenderer svg(strokesScaled(source, size));
    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        svg.render(&painter);
    }
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return png;
}

void put16(QByteArray& out, int v) {
    out.append(static_cast<char>(v & 0xff));
    out.append(static_cast<char>((v >> 8) & 0xff));
}

void put32(QByteArray& out, qsizetype v) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.append(static_cast<char>((v >> shift) & 0xff));
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: opus-icongen <in.svg> <out.ico>\n");
        return 2;
    }
    QFile in(QString::fromLocal8Bit(argv[1]));
    if (!in.open(QIODevice::ReadOnly) || !QSvgRenderer(in.peek(in.size())).isValid()) {
        std::fprintf(stderr, "cannot read %s\n", argv[1]);
        return 1;
    }
    const QByteArray source = in.readAll();
    std::vector<QByteArray> images;
    for (const int size : kSizes) {
        images.push_back(renderPng(source, size));
    }

    // ICONDIR, then one ICONDIRENTRY per image, then the PNG files themselves.
    QByteArray ico;
    put16(ico, 0);
    put16(ico, 1);
    put16(ico, static_cast<int>(images.size()));
    qsizetype offset = 6 + 16 * static_cast<qsizetype>(images.size());
    for (std::size_t i = 0; i < images.size(); ++i) {
        const int size = kSizes[i];
        ico.append(static_cast<char>(size >= 256 ? 0 : size)); // 0 means 256
        ico.append(static_cast<char>(size >= 256 ? 0 : size));
        ico.append('\0'); // palette entries
        ico.append('\0'); // reserved
        put16(ico, 1);    // colour planes
        put16(ico, 32);   // bits per pixel
        put32(ico, images[i].size());
        put32(ico, offset);
        offset += images[i].size();
    }
    for (const QByteArray& png : images) {
        ico.append(png);
    }

    QFile out(QString::fromLocal8Bit(argv[2]));
    if (!out.open(QIODevice::WriteOnly) || out.write(ico) != ico.size()) {
        std::fprintf(stderr, "cannot write %s\n", argv[2]);
        return 1;
    }
    std::printf("wrote %s: %zu sizes, %lld bytes\n", argv[2], images.size(),
                static_cast<long long>(ico.size()));
    return 0;
}
