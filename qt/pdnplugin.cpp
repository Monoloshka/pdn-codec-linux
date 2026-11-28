/*
 * pdnplugin.cpp - плагин QImageIOPlugin для файлов Paint.NET (.pdn).
 *
 * После установки в каталог плагинов Qt (imageformats/) файлы .pdn открывает любая программа
 * на Qt5/Qt6 через QImage / QImageReader / QPixmap: Gwenview, Dolphin (миниатюры),
 * digiKam, KolourPaint, Krita (импорт через Qt), qimgv, LXQt-просмотрщики и т. д.
 *
 * SPDX-License-Identifier: Zlib
 */
#include <QImage>
#include <QImageIOHandler>
#include <QImageIOPlugin>
#include <QIODevice>
#include <QSize>
#include <QVariant>
#include <QtGlobal>
#ifdef PDN_HAVE_QTDBUS
#include <QDBusConnection>
#include <QDBusMessage>
#include <QVariantMap>
#endif

extern "C" {
#include "../src/pdn.h"
#include "../src/pdn_keep.h"
#include "../src/pdn-i18n.h"
}

/* Уведомление рабочего стола (то же, что в модуле gdk-pixbuf). */
static void desktopNotify(const char *icon, const QString &summary, const QString &body, bool warn)
{
    if (warn) qWarning("%s: %s", qUtf8Printable(summary), qUtf8Printable(body));
    else qInfo("%s: %s", qUtf8Printable(summary), qUtf8Printable(body));
#ifdef PDN_HAVE_QTDBUS
    if (qEnvironmentVariableIsSet("PDN_NO_NOTIFY")) return;
    QDBusMessage m = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("/org/freedesktop/Notifications"), QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("Notify"));
    QVariantMap hints;
    hints.insert(QStringLiteral("urgency"), QVariant::fromValue(uchar(warn ? 1 : 0)));
    m << QStringLiteral("pdn-codec") << uint(0) << QString::fromLatin1(icon) << summary << body
      << QStringList() << hints << int(warn ? 15000 : 8000);
    QDBusConnection::sessionBus().call(m, QDBus::Block, 2000);
#else
    Q_UNUSED(icon);
#endif
}

static void notifyLayersLost(int nLayers)
{
    desktopNotify("dialog-warning", QString::fromUtf8(_("Paint.NET layers were merged")),
        QString::asprintf(_("The changes could not be stored as a separate layer (part of the image was "
                            "made more transparent), so the image was saved as a single layer. The %d "
                            "layers of the original file were merged into one and can no longer be "
                            "edited separately."), nLayers), true);
}

static void notifyEditsLayer(int nLayers, const char *layerName)
{
    desktopNotify("dialog-information", QString::fromUtf8(_("Paint.NET: changes saved on a new layer")),
        QString::asprintf(_("The %d layers of the file were kept, and the changes were saved as a "
                            "separate top layer \"%s\". It can be edited, hidden or deleted in Paint.NET."),
                          nLayers, layerName), false);
}

class PdnHandler : public QImageIOHandler
{
    int m_compression = -1;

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
        /* многослойный файл: запомнить, чтобы поворот/отражение сохранили слои (pdn_keep.c) */
        if (img.n_layers > 1)
            pdn_keep_remember(reinterpret_cast<const uint8_t *>(data.constData()), size_t(data.size()),
                              img.rgba, img.width, img.height, img.n_layers);
        if (img.dpi_x > 0 && img.dpi_y > 0) {          /* как QImage у PNG/JPEG */
            out.setDotsPerMeterX(int(img.dpi_x / 0.0254 + 0.5));
            out.setDotsPerMeterY(int(img.dpi_y / 0.0254 + 0.5));
        }
        pdn_image_free(&img);
        *image = out;
        return true;
    }

    bool write(const QImage &image) override
    {
        QIODevice *dev = device();
        if (!dev || image.isNull()) return false;
        /* straight (не premultiplied) RGBA 8 бит: так хранит пиксели Paint.NET */
        const QImage src = image.convertToFormat(QImage::Format_RGBA8888);
        const int w = src.width(), h = src.height();
        QByteArray rgba;
        rgba.resize(qsizetype(w) * h * 4);
        for (int y = 0; y < h; ++y)
            memcpy(rgba.data() + qsizetype(y) * w * 4, src.constScanLine(y), size_t(w) * 4);

        PdnEncodeOptions opts = PDN_ENCODE_OPTIONS_INIT;
        if (image.dotsPerMeterX() > 0) opts.dpi_x = image.dotsPerMeterX() * 0.0254;
        if (image.dotsPerMeterY() > 0) opts.dpi_y = image.dotsPerMeterY() * 0.0254;
        /* QImageWriter::setCompression: 0..100 у Qt -> 0..9 у zlib; -1 - по умолчанию */
        if (m_compression >= 0) opts.compression = qBound(0, (m_compression * 9 + 50) / 100, 9);

        uint8_t *out = nullptr;
        size_t outLen = 0;
        char err[256];
        int nLayers = 0;
        const char *editName = _("Edits");
        const PdnKeepResult kr = pdn_keep_encode(reinterpret_cast<const uint8_t *>(rgba.constData()),
                                                 uint32_t(w), uint32_t(h), &opts, editName, &out, &outLen, &nLayers);
        if (kr == PDN_KEEP_SAVED_EDITS) notifyEditsLayer(nLayers, editName);
        if (kr != PDN_KEEP_SAVED && kr != PDN_KEEP_SAVED_EDITS) {
            if (pdn_encode(reinterpret_cast<const uint8_t *>(rgba.constData()), uint32_t(w), uint32_t(h),
                           &opts, &out, &outLen, err, sizeof err) != PDN_OK)
                return false;
            if (kr == PDN_KEEP_LAYERS_LOST) notifyLayersLost(nLayers);
        }
        const bool ok = dev->write(reinterpret_cast<const char *>(out), qint64(outLen)) == qint64(outLen);
        free(out);
        return ok;
    }

    void setOption(ImageOption option, const QVariant &value) override
    {
        if (option == CompressionRatio) m_compression = value.toInt();
    }

    bool supportsOption(ImageOption option) const override
    {
        return option == Size || option == CompressionRatio;
    }

    QVariant option(ImageOption option) const override
    {
        if (option == CompressionRatio) return m_compression;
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
        if (format == "pdn") return Capabilities(CanRead | CanWrite);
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
