/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "sheet/mupdfstructure.h"
#include "sheet/sheetdocument.h"
#include "sheet/sheetrenderer.h"
#include "sheet/sheetview.h"
#include "sheet/sheettools.h"
#include "sheet/sheetviewer.h"
#include "sheet/sheetthumbnails.h"
#include "sheet/wrappedlist.h"
#include "textview/textprofile.h"
#include "textview/workbook.h"

#include <KZip>

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QListWidget>
#include <QRadioButton>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <QToolButton>

#include <sys/xattr.h>

namespace
{
/** Many large pages of plain paper; drawing one takes @p delay ms. */
class PaperDocument : public SheetDocument
{
public:
    explicit PaperDocument(int pages, int delay = 0)
        : m_pages(pages)
        , m_delay(delay)
    {
    }
    QString kindLabel() const override
    {
        return QStringLiteral("PDF");
    }
    QList<QSizeF> pageSizes() const override
    {
        return QList<QSizeF>(m_pages, QSizeF(595, 842));
    }
    QImage render(int, QSize pageSize, QRect clip) override
    {
        QThread::msleep(m_delay);
        QImage image(clip.isEmpty() ? pageSize : clip.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::white);
        return image;
    }

private:
    int m_pages;
    int m_delay;
};

class LabelledDocument : public PaperDocument
{
public:
    using PaperDocument::PaperDocument;
    QString pageLabel(int page) const override
    {
        return page == 1 ? QStringLiteral("E-101_LIGHTING_PLAN_GROUND-FLOOR_REVISION_12") : QString::number(page + 1);
    }
};

/** A PDF with empty A4 pages. */
QByteArray blankPdf(int pages)
{
    QByteArray pdf("%PDF-1.4\n");
    QList<qsizetype> offsets;
    auto add = [&](const QByteArray &body) {
        offsets.append(pdf.size());
        pdf += QByteArray::number(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
    };
    QByteArray kids;
    for (int i = 0; i < pages; ++i) {
        kids += QByteArray::number(3 + i) + " 0 R ";
    }
    add("<</Type/Catalog/Pages 2 0 R>>");
    add("<</Type/Pages/Kids[" + kids + "]/Count " + QByteArray::number(pages) + ">>");
    for (int i = 0; i < pages; ++i) {
        add("<</Type/Page/Parent 2 0 R/MediaBox[0 0 595 842]/Resources<<>>>>");
    }
    const qsizetype xref = pdf.size();
    pdf += "xref\n0 " + QByteArray::number(offsets.size() + 1) + "\n0000000000 65535 f \n";
    for (qsizetype offset : std::as_const(offsets)) {
        pdf += QByteArray::number(offset).rightJustified(10, '0') + " 00000 n \n";
    }
    pdf += "trailer\n<</Size " + QByteArray::number(offsets.size() + 1) + "/Root 1 0 R>>\nstartxref\n" + QByteArray::number(xref) + "\n%%EOF\n";
    return pdf;
}

bool isBlank(const QImage &image)
{
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if ((image.pixel(x, y) & 0xFFFFFF) != 0xFFFFFF) {
                return false;
            }
        }
    }
    return true;
}
}

class DocumentViewerTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init();

    void testCutCharacter_data();
    void testCutCharacter();
    void testEncodingOfWholeFile();
    void testWorkbookRowsAndColumns();
    void testLongNamesWrapInPanel();
    void testLongPageLabelsWrap();

    void testImagesOfAllViewsWithinLimit();
    void testHiddenViewReleasesImages();
    void testClosingDoesNotWait();
    void testClosingLoadingViewer();

    void testDeleteThread();
    void testRenderShowsChanges();
    void testSaveKeepsLinkAndAttributes();
    void testChangedOnDisk();
    void testFailedSaveKeepsOriginal();
    void testViewerSavesCopyOfChangedFile();
    void testMeasurementWithoutScaleStays();

private:
    /** Answers the next dialogs in turn while a modal one blocks the test. */
    void answer(QList<std::function<void(QDialog *)>> answers)
    {
        m_answers = std::move(answers);
        auto timer = new QTimer(this);
        timer->setInterval(50);
        connect(timer, &QTimer::timeout, this, [this, timer]() {
            auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog) {
                return;
            }
            if (m_answers.isEmpty()) {
                m_unexpected = true;
                dialog->reject();
                return;
            }
            const auto next = m_answers.takeFirst();
            if (m_answers.isEmpty()) {
                timer->deleteLater();
            }
            next(dialog);
        });
        timer->start();
    }
    static QToolButton *buttonWith(QWidget *parent, const QString &toolTip)
    {
        const auto buttons = parent->findChildren<QToolButton *>();
        for (QToolButton *button : buttons) {
            if (button->toolTip().contains(toolTip)) {
                return button;
            }
        }
        return nullptr;
    }

    QString write(const QString &name, const QByteArray &data)
    {
        const QString path = m_dir->filePath(name);
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() ? path : QString();
    }
    std::shared_ptr<SheetDocument> openPdf(const QString &path)
    {
        QString error;
        return SheetDocument::open(path, QStringLiteral("application/pdf"), &error);
    }

    std::unique_ptr<QTemporaryDir> m_dir;
    QList<std::function<void(QDialog *)>> m_answers;
    bool m_unexpected = false;
};

void DocumentViewerTest::init()
{
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
    m_unexpected = false;
}

void DocumentViewerTest::testCutCharacter_data()
{
    QTest::addColumn<QByteArray>("bytes");
    QTest::addColumn<QByteArray>("kept");
    QTest::newRow("empty") << QByteArray() << QByteArray();
    QTest::newRow("ascii") << QByteArray("ab") << QByteArray("ab");
    QTest::newRow("whole") << QByteArray("a\xC5\x82") << QByteArray("a\xC5\x82");
    QTest::newRow("one of two") << QByteArray("a\xC5") << QByteArray("a");
    QTest::newRow("two of three") << QByteArray("a\xE2\x82") << QByteArray("a");
    QTest::newRow("three of four") << QByteArray("a\xF0\x9F\x98") << QByteArray("a");
}

void DocumentViewerTest::testCutCharacter()
{
    QFETCH(QByteArray, bytes);
    QFETCH(QByteArray, kept);
    TextReader::dropCutCharacter(&bytes);
    QCOMPARE(bytes, kept);
}

void DocumentViewerTest::testEncodingOfWholeFile()
{
    // An odd start: two-byte letters are cut at every border of 1 MiB.
    QByteArray utf8("a");
    while (utf8.size() < 5 * 1024 * 1024) {
        utf8 += QByteArray("\xC5\x82").repeated(1000) + "\n\n";
    }
    QString encoding;
    QString error;
    QVERIFY(TextReader::detectEncoding(write(QStringLiteral("utf8.txt"), utf8), &encoding, &error));
    QCOMPARE(encoding, QStringLiteral("UTF-8"));

    TextDocument document;
    QVERIFY(TextReader::readFile(m_dir->filePath(QStringLiteral("utf8.txt")), &document, &error));
    QCOMPARE(document.encoding, QStringLiteral("UTF-8"));

    // The only Polish letter stands far from the beginning.
    const QByteArray windows = QByteArray("text\n").repeated(1000000) + "\xB3\n";
    QVERIFY(TextReader::detectEncoding(write(QStringLiteral("cp1250.txt"), windows), &encoding, &error));
    QCOMPARE(encoding, QStringLiteral("Windows-1250"));
}

void DocumentViewerTest::testWorkbookRowsAndColumns()
{
    const QString path = m_dir->filePath(QStringLiteral("book.xlsx"));
    KZip zip(path);
    QVERIFY(zip.open(QIODevice::WriteOnly));
    zip.writeFile(QStringLiteral("xl/workbook.xml"),
                  "<workbook xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
                  "<sheets><sheet name=\"A\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>");
    zip.writeFile(QStringLiteral("xl/_rels/workbook.xml.rels"),
                  "<Relationships><Relationship Id=\"rId1\" Target=\"worksheets/sheet1.xml\"/></Relationships>");
    zip.writeFile(QStringLiteral("xl/worksheets/sheet1.xml"),
                  "<worksheet><cols><col min=\"-5\" max=\"2\" width=\"9\"/></cols><sheetData>"
                  "<row r=\"3\"><c r=\"B3\"><v>33</v></c></row>"
                  "<row r=\"1\"><c r=\"A1\"><v>11</v></c><c r=\"ZZZZZZZZZZZZ1\"><v>5</v></c></row>"
                  "<row r=\"-7\"><c r=\"A1\"><v>4</v></c></row>"
                  "</sheetData></worksheet>");
    QVERIFY(zip.close());

    Workbook book;
    QString error;
    QVERIFY2(XlsxReader::readFile(path, &book, &error, QLocale::c()), qPrintable(error));
    QCOMPARE(book.sheets.size(), 1);
    const WorkbookSheet &sheet = book.sheets.constFirst();
    QVERIFY(sheet.rows.size() >= 3);
    QCOMPARE(sheet.rows.at(0).at(0).text, QStringLiteral("11"));
    QCOMPARE(sheet.rows.at(2).at(1).text, QStringLiteral("33"));
    QVERIFY(sheet.columns <= Workbook::MaxColumns);
}

void DocumentViewerTest::testImagesOfAllViewsWithinLimit()
{
    constexpr int Views = 3;
    auto document = std::make_shared<PaperDocument>(40);
    SheetRenderer renderer(document);
    std::vector<std::unique_ptr<SheetView>> views;
    for (int i = 0; i < Views; ++i) {
        views.push_back(std::make_unique<SheetView>(document.get(), &renderer));
        views.back()->resize(1400, 900);
        views.back()->show();
        QVERIFY(QTest::qWaitForWindowExposed(views.back().get()));
    }
    qint64 most = 0;
    for (int page = 0; page < 40; ++page) {
        qint64 total = 0;
        for (const auto &view : views) {
            view->goToPage(page);
            QTest::qWait(15);
        }
        for (const auto &view : views) {
            total += view->cachedPixels();
        }
        most = std::max(most, total);
    }
    QVERIFY(most > 10'000'000);
    // The limit, and what is in view at the moment.
    QVERIFY2(most <= 80'000'000 + Views * 12'000'000, qPrintable(QString::number(most)));
}

void DocumentViewerTest::testHiddenViewReleasesImages()
{
    auto document = std::make_shared<PaperDocument>(10);
    SheetRenderer renderer(document);
    SheetView view(document.get(), &renderer);
    view.resize(1000, 800);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    for (int page = 0; page < 6; ++page) {
        view.goToPage(page);
        QTest::qWait(30);
    }
    const qint64 full = view.cachedPixels();
    view.hide();
    QTRY_VERIFY_WITH_TIMEOUT(view.cachedPixels() <= full / 3, 6000);
    QVERIFY(view.cachedPixels() > 0);
    // Back again the missing pages are drawn.
    view.show();
    view.goToPage(1);
    const qint64 kept = view.cachedPixels();
    QTRY_VERIFY(view.cachedPixels() > kept);
}

void DocumentViewerTest::testClosingDoesNotWait()
{
    auto document = std::make_shared<PaperDocument>(3, 1500);
    auto renderer = std::make_unique<SheetRenderer>(document);
    auto view = std::make_unique<SheetView>(document.get(), renderer.get());
    view->resize(800, 600);
    view->show();
    QVERIFY(QTest::qWaitForWindowExposed(view.get()));
    QTest::qWait(200);
    QElapsedTimer timer;
    timer.start();
    view.reset();
    renderer.reset();
    QVERIFY2(timer.elapsed() < 500, qPrintable(QString::number(timer.elapsed())));
    // The page being drawn still has its document.
    std::weak_ptr<PaperDocument> left = document;
    document.reset();
    QTRY_VERIFY_WITH_TIMEOUT(left.expired(), 5000);
}

void DocumentViewerTest::testClosingLoadingViewer()
{
    const QString path = write(QStringLiteral("a.pdf"), blankPdf(300));
    for (int wait : {0, 1, 5, 20, 60}) {
        auto viewer = std::make_unique<SheetViewer>();
        viewer->resize(800, 600);
        viewer->show();
        viewer->openFile(QUrl::fromLocalFile(path), QStringLiteral("application/pdf"));
        QTest::qWait(wait);
        viewer.reset();
        QTest::qWait(20);
    }
}

void DocumentViewerTest::testDeleteThread()
{
    const auto document = openPdf(write(QStringLiteral("a.pdf"), blankPdf(2)));
    QVERIFY(document);
    const QString author = QStringLiteral("Tester");
    auto idOf = [&](const QString &text) {
        const QList<SheetComment> comments = document->comments();
        for (const SheetComment &comment : comments) {
            if (comment.text == text) {
                return comment.id;
            }
        }
        return -1;
    };
    QVERIFY(document->addComment(0, QPointF(100, 100), QStringLiteral("first"), author));
    QVERIFY(document->addComment(0, QPointF(200, 200), QStringLiteral("other"), author));
    QVERIFY(document->addReply(idOf(QStringLiteral("first")), QStringLiteral("reply"), author));
    QVERIFY(document->addReply(idOf(QStringLiteral("reply")), QStringLiteral("nested"), author));
    QVERIFY(document->setResolved(idOf(QStringLiteral("first")), true, author));
    QCOMPARE(document->comments().size(), 4);

    QVERIFY(document->deleteComment(idOf(QStringLiteral("first"))));
    QCOMPARE(document->comments().size(), 1);
    QCOMPARE(document->comments().constFirst().text, QStringLiteral("other"));

    // Nothing of the thread is left in the file, not even the done mark.
    QString error;
    const QString saved = m_dir->filePath(QStringLiteral("saved.pdf"));
    QVERIFY2(document->save(&error, saved), qPrintable(error));
    const auto again = openPdf(saved);
    QVERIFY(again);
    QCOMPARE(again->comments().size(), 1);
    // comments() hides done marks; this lists every annotation.
    QCOMPARE(MuPdfStructure(saved).annotations().size(), 1);
}

void DocumentViewerTest::testRenderShowsChanges()
{
    const auto document = openPdf(write(QStringLiteral("a.pdf"), blankPdf(1)));
    QVERIFY(document);
    const QSize size(595, 842);
    QVERIFY(isBlank(document->render(0, size, QRect())));
    QVERIFY(document->addRectangle(0, QRectF(100, 100, 200, 100), qRgb(255, 0, 0), QStringLiteral("frame"), QStringLiteral("Tester")));
    QVERIFY(!isBlank(document->render(0, size, QRect())));
    QVERIFY(document->deleteComment(document->comments().constFirst().id));
    QVERIFY(isBlank(document->render(0, size, QRect())));
}

void DocumentViewerTest::testSaveKeepsLinkAndAttributes()
{
    const QString path = write(QStringLiteral("real.pdf"), blankPdf(1));
    const QString link = m_dir->filePath(QStringLiteral("link.pdf"));
    QVERIFY(QFile::link(path, link));
    const auto permissions = QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::WriteGroup;
    QVERIFY(QFile::setPermissions(path, permissions));
    const bool attributes = ::setxattr(QFile::encodeName(path).constData(), "user.xdg.tags", "work", 4, 0) == 0;

    const auto document = openPdf(link);
    QVERIFY(document);
    QVERIFY(document->addComment(0, QPointF(100, 100), QStringLiteral("note"), QStringLiteral("Tester")));
    QVERIFY(document->isDirty());
    QString error;
    QVERIFY2(document->save(&error), qPrintable(error));
    QVERIFY(!document->isDirty());
    QVERIFY(!document->changedOnDisk());

    QVERIFY(QFileInfo(link).isSymLink());
    QCOMPARE(openPdf(path)->comments().size(), 1);
    QCOMPARE(QFile::permissions(path) & (QFile::ReadOther | QFile::WriteGroup | QFile::ReadGroup), QFile::WriteGroup | QFile::ReadGroup);
    if (attributes) {
        char value[8] = {};
        QCOMPARE(::getxattr(QFile::encodeName(path).constData(), "user.xdg.tags", value, sizeof(value)), 4);
        QCOMPARE(QByteArray(value), QByteArray("work"));
    }

    // Saving a second time works on the file just written.
    QVERIFY(document->addComment(0, QPointF(200, 200), QStringLiteral("second"), QStringLiteral("Tester")));
    QVERIFY2(document->save(&error), qPrintable(error));
    QCOMPARE(openPdf(path)->comments().size(), 2);
}

void DocumentViewerTest::testChangedOnDisk()
{
    const QString path = write(QStringLiteral("a.pdf"), blankPdf(1));
    const auto document = openPdf(path);
    QVERIFY(document);
    QVERIFY(document->addComment(0, QPointF(100, 100), QStringLiteral("note"), QStringLiteral("Tester")));
    QVERIFY(!document->changedOnDisk());
    // Replaced by a rename, as programs save.
    const QByteArray newer = blankPdf(3);
    const QString temporary = write(QStringLiteral("new.pdf"), newer);
    QVERIFY(QFile::remove(path));
    QVERIFY(QFile::rename(temporary, path));
    QVERIFY(document->changedOnDisk());

    QString error;
    const QString copy = m_dir->filePath(QStringLiteral("copy.pdf"));
    QVERIFY2(document->save(&error, copy), qPrintable(error));
    QCOMPARE(openPdf(copy)->comments().size(), 1);
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), newer);
}

void DocumentViewerTest::testFailedSaveKeepsOriginal()
{
    const QString path = write(QStringLiteral("a.pdf"), blankPdf(1));
    const auto document = openPdf(path);
    QVERIFY(document);
    QVERIFY(document->addComment(0, QPointF(100, 100), QStringLiteral("note"), QStringLiteral("Tester")));
    QString error;
    QVERIFY(!document->save(&error, m_dir->filePath(QStringLiteral("missing/a.pdf"))));
    QVERIFY(!error.isEmpty());
    QVERIFY(document->isDirty());
    QCOMPARE(openPdf(path)->comments().size(), 0);
}

void DocumentViewerTest::testViewerSavesCopyOfChangedFile()
{
    const QString path = write(QStringLiteral("plan.pdf"), blankPdf(1));
    SheetViewer viewer;
    viewer.resize(800, 600);
    viewer.show();
    QSignalSpy loaded(&viewer, &ContentViewer::loaded);
    viewer.openFile(QUrl::fromLocalFile(path), QStringLiteral("application/pdf"));
    QTRY_COMPARE(loaded.count(), 1);
    auto view = viewer.findChild<SheetView *>();
    QVERIFY(view);
    QToolButton *note = buttonWith(viewer.sidePanel(), QStringLiteral("Add a note"));
    QVERIFY(note);

    // Cancelled: nothing changes.
    answer({[](QDialog *dialog) {
        dialog->reject();
    }});
    note->click();
    QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, QPoint(400, 300));
    QVERIFY(m_answers.isEmpty());
    QVERIFY(!viewer.hasUnsavedChanges());

    answer({[](QDialog *dialog) {
        auto input = qobject_cast<QInputDialog *>(dialog);
        QVERIFY(input);
        input->setTextValue(QStringLiteral("Check this"));
        input->accept();
    }});
    note->click();
    QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, QPoint(400, 300));
    QVERIFY(m_answers.isEmpty());
    QVERIFY(viewer.hasUnsavedChanges());

    const QByteArray newer = blankPdf(2);
    QVERIFY(QFile::remove(path));
    write(QStringLiteral("plan.pdf"), newer);
    auto press = [](QDialogButtonBox::ButtonRole role) {
        return [role](QDialog *dialog) {
            auto box = dialog->findChild<QDialogButtonBox *>();
            QVERIFY(box);
            const auto buttons = box->buttons();
            for (QAbstractButton *button : buttons) {
                if (box->buttonRole(button) == role) {
                    button->click();
                    return;
                }
            }
            dialog->reject();
        };
    };
    answer({press(QDialogButtonBox::RejectRole)});
    QVERIFY(!viewer.save());
    QVERIFY(viewer.hasUnsavedChanges());
    QCOMPARE(QDir(m_dir->path()).entryList(QDir::Files).size(), 1);

    answer({press(QDialogButtonBox::YesRole)});
    QVERIFY(viewer.save());
    QVERIFY(!viewer.hasUnsavedChanges());
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), newer);
    const QStringList files = QDir(m_dir->path()).entryList({QStringLiteral("plan (*).pdf")}, QDir::Files);
    QCOMPARE(files.size(), 1);
    QCOMPARE(openPdf(m_dir->filePath(files.constFirst()))->comments().size(), 1);
}

void DocumentViewerTest::testMeasurementWithoutScaleStays()
{
    SheetViewer viewer;
    viewer.resize(1000, 700);
    viewer.show();
    QSignalSpy loaded(&viewer, &ContentViewer::loaded);
    viewer.openFile(QUrl::fromLocalFile(write(QStringLiteral("plan.pdf"), blankPdf(1))), QStringLiteral("application/pdf"));
    QTRY_COMPARE(loaded.count(), 1);
    auto view = viewer.findChild<SheetView *>();
    auto measure = viewer.findChild<SheetMeasure *>();
    QVERIFY(view && measure);
    measure->setActive(true);
    QTest::qWait(300);
    QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, QPoint(300, 200));
    QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, QPoint(600, 200));
    QToolButton *toFile = buttonWith(&viewer, QStringLiteral("Add the measurements to the file"));
    QVERIFY(toFile);

    // Told about the scale, asked for it, gives up: the measurement stays.
    answer({[](QDialog *dialog) {
                dialog->accept();
            },
            [](QDialog *dialog) {
                dialog->reject();
            }});
    toFile->click();
    QVERIFY(m_answers.isEmpty());
    QVERIFY(!viewer.hasUnsavedChanges());

    // Now the scale is set (the ratio is preselected), then it goes to the file.
    answer({[](QDialog *dialog) {
                dialog->accept();
            },
            [](QDialog *dialog) {
                const auto choices = dialog->findChildren<QRadioButton *>();
                for (QRadioButton *choice : choices) {
                    if (choice->text().contains(QStringLiteral("Drawing scale"))) {
                        choice->setChecked(true);
                    }
                }
                dialog->accept();
            }});
    toFile->click();
    QVERIFY(m_answers.isEmpty());
    toFile->click();
    QVERIFY(viewer.hasUnsavedChanges());
    QVERIFY(!m_unexpected);
}

void DocumentViewerTest::testLongNamesWrapInPanel()
{
    QListWidget list;
    WrappedListDelegate::enable(&list);
    new QListWidgetItem(QStringLiteral("Short"), &list);
    new QListWidgetItem(QStringLiteral("A long title of a chapter that does not fit in a single line"), &list);
    auto layer = new QListWidgetItem(QStringLiteral("E_LIGHTING_GROUND-FLOOR_EMERGENCY_LUMINAIRES"), &list);
    layer->setCheckState(Qt::Checked);
    new QListWidgetItem(QString(60, QLatin1Char('W')), &list);
    auto nested = new QListWidgetItem(QStringLiteral("A long title of a chapter that does not fit in a single line"), &list);
    nested->setData(WrappedListDelegate::LevelRole, 3);
    list.resize(160, 600);
    list.show();
    QVERIFY(QTest::qWaitForWindowExposed(&list));
    if (const QString shots = qEnvironmentVariable("DOLPHIN_TEST_SHOTS"); !shots.isEmpty()) {
        list.grab().save(shots + QStringLiteral("/wrapped.png"));
    }
    auto height = [&list](int row) {
        return list.visualItemRect(list.item(row)).height();
    };
    const int line = list.fontMetrics().height();
    for (int row = 1; row < list.count(); ++row) {
        QVERIFY2(height(row) >= height(0) + line, qPrintable(QString::number(row)));
        QVERIFY(list.visualItemRect(list.item(row)).right() <= list.viewport()->width());
    }
    QVERIFY(height(4) > height(1)); // less room because of the indent
    QCOMPARE(layer->text(), QStringLiteral("E_LIGHTING_GROUND-FLOOR_EMERGENCY_LUMINAIRES"));

    // A wider panel: one line is enough again.
    list.resize(1200, 600);
    QTRY_COMPARE(height(1), height(0));
    QTRY_COMPARE(height(2), height(0));
}

void DocumentViewerTest::testLongPageLabelsWrap()
{
    auto document = std::make_shared<LabelledDocument>(3);
    SheetRenderer renderer(document);
    SheetThumbnails thumbnails(document.get(), &renderer);
    thumbnails.resize(160, 600);
    thumbnails.show();
    QVERIFY(QTest::qWaitForWindowExposed(&thumbnails));
    QTest::qWait(300);
    if (const QString shots = qEnvironmentVariable("DOLPHIN_TEST_SHOTS"); !shots.isEmpty()) {
        thumbnails.grab().save(shots + QStringLiteral("/labels.png"));
    }
    const int narrow = thumbnails.item(1)->sizeHint().height();
    thumbnails.resize(1000, 600);
    QTRY_VERIFY(thumbnails.item(1)->sizeHint().height() < narrow);
}

QTEST_MAIN(DocumentViewerTest)

#include "documentviewertest.moc"
