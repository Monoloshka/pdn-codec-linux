// Проверка плагина Qt: QImageReader / QImage / QBuffer. Запуск: tests/run_qt_test.sh
#include <QBuffer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <cstdio>
#include <cstdlib>

static int fails = 0;
static void check(const char *name, bool ok, const QString &extra = QString())
{
    printf("%s %s %s\n", ok ? "OK  " : "FAIL", name, qPrintable(extra));
    if (!ok) ++fails;
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    if (argc < 3) { fprintf(stderr, "usage: qt_test file.pdn reference.png\n"); return 2; }
    const QString pdn = argv[1], png = argv[2];

    check("'pdn' среди поддерживаемых форматов", QImageReader::supportedImageFormats().contains("pdn"));
    check("MIME image/x-paintnet", QImageReader::supportedMimeTypes().contains("image/x-paintnet"));

    QImageReader r(pdn);
    check("canRead() по сигнатуре (без расширения в имени тоже)", r.canRead(), QString::fromLatin1(r.format()));
    const QSize sz = r.size();
    check("size() без декодирования пикселей", sz.isValid(), QString("%1x%2").arg(sz.width()).arg(sz.height()));

    QImage img = r.read();
    check("read()", !img.isNull(), QString("%1x%2 fmt=%3").arg(img.width()).arg(img.height()).arg(int(img.format())));

    QImage ref(png);
    if (!img.isNull() && !ref.isNull()) {
        img = img.convertToFormat(QImage::Format_RGBA8888);
        ref = ref.convertToFormat(QImage::Format_RGBA8888);
        int maxd = 0;
        for (int y = 0; y < img.height(); ++y) {
            const uchar *a = img.constScanLine(y), *b = ref.constScanLine(y);
            for (int i = 0; i < img.width() * 4; ++i) maxd = std::max(maxd, std::abs(int(a[i]) - int(b[i])));
        }
        check("пиксели совпадают с эталонным PNG (допуск 2)", img.size() == ref.size() && maxd <= 2,
              QString("макс. отклонение %1").arg(maxd));
    } else {
        check("эталонный PNG загружен", false);
    }

    QImage direct(pdn);
    check("QImage(path) напрямую", !direct.isNull());

    // чтение из памяти (не файл) - так делают браузеры файлов и плагины KDE
    QFile f(pdn); f.open(QIODevice::ReadOnly);
    QByteArray bytes = f.readAll();
    QBuffer buf(&bytes); buf.open(QIODevice::ReadOnly);
    QImageReader r2(&buf);
    check("чтение из QBuffer без имени файла", r2.canRead() && !r2.read().isNull());

    QImageReader r3(pdn);
    r3.setScaledSize(QSize(128, 128));
    QImage th = r3.read();
    check("setScaledSize (миниатюра для Dolphin/Gwenview)", th.width() == 128 && th.height() == 128);

    QFile bad("/etc/hostname");
    QImageReader r4(&bad);
    check("посторонний файл не принимается", !r4.canRead() || r4.format() != "pdn");

    // разрешение, как у PNG/JPEG
    check("dotsPerMeter из файла (~96 dpi)", qAbs(direct.dotsPerMeterX() - 3780) <= 2,
          QString("%1 точек/м").arg(direct.dotsPerMeterX()));

    // запись: QImage::save / QImageWriter, затем чтение обратно
    QImage src = QImage(pdn).convertToFormat(QImage::Format_RGBA8888).mirrored(true, false);
    src.setDotsPerMeterX(11811);   // 300 dpi
    src.setDotsPerMeterY(11811);
    QByteArray written;
    QBuffer wb(&written); wb.open(QIODevice::WriteOnly);
    check("QImageWriter поддерживает pdn", QImageWriter::supportedImageFormats().contains("pdn"));
    const bool saved = src.save(&wb, "pdn");
    check("QImage::save(..., \"pdn\")", saved && written.startsWith("PDN3"), QString("%1 байт").arg(written.size()));
    QImage rt;
    rt.loadFromData(written);
    check("разрешение 300 dpi сохранилось", qAbs(rt.dotsPerMeterX() - 11811) <= 2, QString::number(rt.dotsPerMeterX()));
    rt = rt.convertToFormat(QImage::Format_RGBA8888);
    QImage srcCmp = src; srcCmp.setDotsPerMeterX(rt.dotsPerMeterX()); srcCmp.setDotsPerMeterY(rt.dotsPerMeterY());
    check("записанное читается назад пиксель в пиксель", rt.size() == src.size() && rt == srcCmp);

    QByteArray w0, w9;
    { QBuffer b(&w0); b.open(QIODevice::WriteOnly); QImageWriter wr(&b, "pdn"); wr.setCompression(0);   wr.write(src); }
    { QBuffer b(&w9); b.open(QIODevice::WriteOnly); QImageWriter wr(&b, "pdn"); wr.setCompression(100); wr.write(src); }
    check("QImageWriter::setCompression влияет на размер", w0.size() > w9.size(),
          QString("0 -> %1 байт, 100 -> %2 байт").arg(w0.size()).arg(w9.size()));

    QByteArray trunc = bytes.left(bytes.size() / 2);
    QBuffer tb(&trunc); tb.open(QIODevice::ReadOnly);
    QImageReader r5(&tb, "pdn");
    check("обрезанный файл даёт ошибку, а не падение", r5.read().isNull());

    printf("\n%s\n", fails ? "ЕСТЬ ОШИБКИ" : "всё хорошо");
    return fails ? 1 : 0;
}
