/*
 * pdnplugin.cpp - плагин QImageIOPlugin для файлов Paint.NET (.pdn).
 *
 * После установки в каталог плагинов Qt (imageformats/) файлы .pdn открывает любая программа
 * на Qt5/Qt6 через QImage / QImageReader / QPixmap: Gwenview, Dolphin (миниатюры),
 * digiKam, KolourPaint, Krita (импорт через Qt), qimgv, LXQt-просмотрщики и т. д.
 *
 * SPDX-License-Identifier: MIT
 */
#include <QImage>
#include <QImageIOHandler>
#include <QImageIOPlugin>
#include <QIODevice>
#include <QSize>
#include <QVariant>

extern "C" {
#include "../src/pdn.h"
}

class PdnHandler : public QImageIOHandler
{
public:
    static bool canRead(QIODevice *dev)
    {
        return dev && dev->peek(4) == "PDN3";
    }

    bool canRead() const override
    {
        if (!canRead(device())) return false;
        setFormat("pdn");
        return true;
    }

    bool read(QImage *image) override
    {
        QIODevice *dev = device();
        if (!dev) return false;
        const QByteArray data = dev->readAll();

        PdnImage img;
        char err[256];
        if (pdn_decode(reinterpret_cast<const uint8_t *>(data.constData()), size_t(data.size()),
                       &img, err, sizeof err) != PDN_OK)
            return false;

        const int w = int(img.width), h = int(img.height);
        QImage out(w, h, img.has_alpha ? QImage::Format_RGBA8888 : QImage::Format_RGB888);
        if (out.isNull()) { pdn_image_free(&img); return false; }
        for (int y = 0; y < h; ++y) {
            const uint8_t *s = img.rgba + size_t(y) * size_t(w) * 4;
            uchar *d = out.scanLine(y);
            if (img.has_alpha) {
                memcpy(d, s, size_t(w) * 4);
            } else {
                for (int x = 0; x < w; ++x, s += 4, d += 3) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; }
            }
        }
        pdn_image_free(&img);
        *image = out;
        return true;
    }

    bool supportsOption(ImageOption option) const override
    {
        return option == Size;
    }

    QVariant option(ImageOption option) const override
    {
        if (option != Size) return QVariant();
        QIODevice *dev = device();
        if (!dev) return QVariant();
        /* размер берём из XML-заголовка, не декодируя пиксели */
        const QByteArray head = dev->peek(7);
        if (head.size() < 7 || !head.startsWith("PDN3")) return QVariant();
        const int xmlLen = uchar(head[4]) | (uchar(head[5]) << 8) | (uchar(head[6]) << 16);
        const QByteArray hdr = dev->peek(7 + xmlLen);
        uint32_t w = 0, h = 0;
        if (pdn_header_info(reinterpret_cast<const uint8_t *>(hdr.constData()), size_t(hdr.size()),
                            &w, &h, nullptr) != PDN_OK || !w || !h)
            return QVariant();
        return QSize(int(w), int(h));
    }
};

class PdnPlugin : public QImageIOPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.qt-project.Qt.QImageIOHandlerFactoryInterface" FILE "pdn.json")

public:
    Capabilities capabilities(QIODevice *device, const QByteArray &format) const override
    {
        if (format == "pdn") return Capabilities(CanRead);
        if (!format.isEmpty()) return Capabilities();
        if (!device || !device->isOpen() || !device->isReadable()) return Capabilities();
        return PdnHandler::canRead(device) ? Capabilities(CanRead) : Capabilities();
    }

    QImageIOHandler *create(QIODevice *device, const QByteArray &format) const override
    {
        auto *h = new PdnHandler;
        h->setDevice(device);
        h->setFormat(format.isEmpty() ? QByteArray("pdn") : format);
        return h;
    }
};

#include "pdnplugin.moc"
