/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "mupdfstructure.h"

#include "dolphindebug.h"

extern "C" {
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
}

#include <KLocalizedString>

#include <QFile>
#include <QFileInfo>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <cerrno>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <vector>

namespace
{
/** Points per Bézier curve when flattened. */
constexpr int CurveSteps = 8;

/** Cache of MuPDF per document (by default 256 MB); pages are drawn by PDFium, not from it. */
constexpr size_t StoreSize = 32 << 20;

/** Owner, permissions and extended attributes (tags and ratings of Dolphin), as far as allowed. */
void copyAttributes(const char *from, const char *to)
{
    struct stat info;
    if (::stat(from, &info) != 0) {
        return;
    }
    // The owner first: changing it clears special permission bits.
    [[maybe_unused]] const int owner = ::chown(to, info.st_uid, info.st_gid);
    ::chmod(to, info.st_mode & 07777);
    const ssize_t size = ::listxattr(from, nullptr, 0);
    if (size <= 0) {
        return;
    }
    std::vector<char> names(size);
    const ssize_t used = ::listxattr(from, names.data(), names.size());
    for (ssize_t at = 0; at < used; at += ssize_t(strlen(&names[at])) + 1) {
        const char *name = &names[at];
        const ssize_t length = ::getxattr(from, name, nullptr, 0);
        if (length < 0) {
            continue;
        }
        std::vector<char> value(length);
        if (::getxattr(from, name, value.data(), value.size()) == length) {
            ::setxattr(to, name, value.data(), value.size(), 0);
        }
    }
}

/** The new file is on the disk before it replaces the old one. */
bool flushToDisk(const char *path)
{
    const int file = ::open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) {
        return false;
    }
    const bool ok = ::fsync(file) == 0;
    ::close(file);
    return ok;
}

/**
 * Collects the pieces of one path; they go to the snap geometry once the
 * path is painted (a clipping path is never painted and is dropped).
 */
struct PathCollector {
    fz_matrix ctm;
    float startX = 0;
    float startY = 0;
    float curX = 0;
    float curY = 0;
    SnapGeometry::Builder *builder = nullptr;
    std::vector<float> curve;

    fz_point map(float x, float y) const
    {
        return fz_transform_point(fz_make_point(x, y), ctm);
    }

    void moveTo(float x, float y)
    {
        startX = curX = x;
        startY = curY = y;
    }

    void lineTo(float x, float y)
    {
        const fz_point a = map(curX, curY);
        const fz_point b = map(x, y);
        builder->line(a.x, a.y, b.x, b.y);
        curX = x;
        curY = y;
    }

    void curveTo(float x1, float y1, float x2, float y2, float x3, float y3)
    {
        curve.clear();
        for (int i = 0; i <= CurveSteps; ++i) {
            const float t = float(i) / CurveSteps;
            const float u = 1 - t;
            const float a = u * u * u;
            const float b = 3 * u * u * t;
            const float c = 3 * u * t * t;
            const float e = t * t * t;
            const fz_point p = map(a * curX + b * x1 + c * x2 + e * x3, a * curY + b * y1 + c * y2 + e * y3);
            curve.push_back(p.x);
            curve.push_back(p.y);
        }
        builder->curve(curve);
        curX = x3;
        curY = y3;
    }

    void close()
    {
        if (curX != startX || curY != startY) {
            lineTo(startX, startY);
        }
        curX = startX;
        curY = startY;
    }
};

PathCollector *collector(void *arg)
{
    return static_cast<PathCollector *>(arg);
}

const fz_path_walker Walker = {
    [](fz_context *, void *arg, float x, float y) {
        collector(arg)->moveTo(x, y);
    },
    [](fz_context *, void *arg, float x, float y) {
        collector(arg)->lineTo(x, y);
    },
    [](fz_context *, void *arg, float x1, float y1, float x2, float y2, float x3, float y3) {
        collector(arg)->curveTo(x1, y1, x2, y2, x3, y3);
    },
    [](fz_context *, void *arg) {
        collector(arg)->close();
    },
    [](fz_context *, void *arg, float x1, float y1, float x2, float y2) {
        // Quadratic curve as a cubic one.
        PathCollector *c = collector(arg);
        c->curveTo(c->curX + 2.f / 3 * (x1 - c->curX), c->curY + 2.f / 3 * (y1 - c->curY), x2 + 2.f / 3 * (x1 - x2), y2 + 2.f / 3 * (y1 - y2), x2, y2);
    },
    [](fz_context *, void *arg, float x2, float y2, float x3, float y3) {
        PathCollector *c = collector(arg);
        c->curveTo(c->curX, c->curY, x2, y2, x3, y3);
    },
    [](fz_context *, void *arg, float x1, float y1, float x3, float y3) {
        collector(arg)->curveTo(x1, y1, x3, y3, x3, y3);
    },
    [](fz_context *, void *arg, float x1, float y1, float x2, float y2) {
        PathCollector *c = collector(arg);
        c->moveTo(x1, y1);
        c->lineTo(x2, y1);
        c->lineTo(x2, y2);
        c->lineTo(x1, y2);
        c->close();
    },
};

struct GeometryDevice {
    fz_device super;
    SnapGeometry::Builder *builder;
};

void walk(fz_context *ctx, fz_device *dev, const fz_path *path, fz_matrix ctm)
{
    PathCollector state;
    state.ctm = ctm;
    state.builder = reinterpret_cast<GeometryDevice *>(dev)->builder;
    fz_walk_path(ctx, path, &Walker, &state);
}

void fillPath(fz_context *ctx, fz_device *dev, const fz_path *path, int, fz_matrix ctm, fz_colorspace *, const float *, float, fz_color_params)
{
    walk(ctx, dev, path, ctm);
}

void strokePath(fz_context *ctx, fz_device *dev, const fz_path *path, const fz_stroke_state *, fz_matrix ctm, fz_colorspace *, const float *, float, fz_color_params)
{
    walk(ctx, dev, path, ctm);
}

/** Runs @p pageNumber through the geometry device. Plain C: fz_try uses setjmp. */
bool collectGeometry(fz_context *ctx, fz_document *document, int pageNumber, SnapGeometry::Builder *builder)
{
    fz_page *page = nullptr;
    fz_device *device = nullptr;
    bool ok = true;
    fz_var(page);
    fz_var(device);
    fz_try(ctx)
    {
        page = fz_load_page(ctx, document, pageNumber);
        auto geometry = fz_new_derived_device(ctx, GeometryDevice);
        geometry->builder = builder;
        geometry->super.fill_path = fillPath;
        geometry->super.stroke_path = strokePath;
        device = &geometry->super;
        fz_run_page(ctx, page, device, fz_identity, nullptr);
        fz_close_device(ctx, device);
    }
    fz_always(ctx)
    {
        fz_drop_device(ctx, device);
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx)
    {
        ok = false;
    }
    return ok;
}

struct ViewportMeasure {
    char unit[32] = {};
    char label[64] = {};
    float factor = 0;
    float area = 0;
};

/** Reads the /VP measure dictionaries of a page. Plain C: fz_try uses setjmp. */
int readViewports(fz_context *ctx, fz_document *document, int pageNumber, ViewportMeasure *out, int capacity)
{
    fz_page *page = nullptr;
    int count = 0;
    fz_var(page);
    fz_var(count);
    fz_try(ctx)
    {
        page = fz_load_page(ctx, document, pageNumber);
        pdf_page *pdfPage = pdf_page_from_fz_page(ctx, page);
        pdf_obj *viewports = pdfPage ? pdf_dict_gets(ctx, pdfPage->obj, "VP") : nullptr;
        const int n = pdf_is_array(ctx, viewports) ? pdf_array_len(ctx, viewports) : 0;
        for (int i = 0; i < n && count < capacity; ++i) {
            pdf_obj *viewport = pdf_array_get(ctx, viewports, i);
            pdf_obj *measure = pdf_dict_gets(ctx, viewport, "Measure");
            if (!pdf_is_dict(ctx, measure) || strcmp(pdf_to_name(ctx, pdf_dict_gets(ctx, measure, "Subtype")), "RL") != 0) {
                continue;
            }
            pdf_obj *x = pdf_dict_gets(ctx, measure, "X");
            pdf_obj *format = pdf_is_array(ctx, x) ? pdf_array_get(ctx, x, 0) : nullptr;
            pdf_obj *factor = pdf_dict_gets(ctx, format, "C");
            if (!pdf_is_dict(ctx, format) || !pdf_is_number(ctx, factor)) {
                continue;
            }
            ViewportMeasure &m = out[count++];
            m.factor = pdf_to_real(ctx, factor);
            snprintf(m.unit, sizeof(m.unit), "%s", pdf_to_text_string(ctx, pdf_dict_gets(ctx, format, "U")));
            snprintf(m.label, sizeof(m.label), "%s", pdf_to_text_string(ctx, pdf_dict_gets(ctx, measure, "R")));
            pdf_obj *box = pdf_dict_gets(ctx, viewport, "BBox");
            if (pdf_is_array(ctx, box) && pdf_array_len(ctx, box) == 4) {
                const float x0 = pdf_to_real(ctx, pdf_array_get(ctx, box, 0));
                const float y0 = pdf_to_real(ctx, pdf_array_get(ctx, box, 1));
                const float x1 = pdf_to_real(ctx, pdf_array_get(ctx, box, 2));
                const float y1 = pdf_to_real(ctx, pdf_array_get(ctx, box, 3));
                m.area = std::abs((x1 - x0) * (y1 - y0));
            }
        }
    }
    fz_always(ctx)
    {
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx)
    {
        count = -1;
    }
    return count;
}

/** Annotations of one page as plain data (no C++ objects: fz_try uses setjmp). */
struct RawAnnotation {
    int index;
    char type[32];
    char author[128];
    const char *contents; // owned by the document, copied right after
    fz_rect rect;
    int64_t modified;
    int flags;
    int dimension;
    int object;
    int replyTo;
    char state[32];
    int photo;
};

int pageCount(fz_context *ctx, fz_document *document)
{
    int count = 0;
    fz_var(count);
    fz_try(ctx)
    {
        count = fz_count_pages(ctx, document);
    }
    fz_catch(ctx)
    {
        count = 0;
    }
    return count;
}

/** Calls @p visit for each annotation of @p pageNumber; stops when it returns false. */
template<typename Visit>
bool forEachAnnotation(fz_context *ctx, pdf_document *document, int pageNumber, Visit visit)
{
    pdf_page *page = nullptr;
    bool ok = true;
    fz_var(page);
    fz_try(ctx)
    {
        page = pdf_load_page(ctx, document, pageNumber);
        int index = 0;
        for (pdf_annot *annot = pdf_first_annot(ctx, page); annot; annot = pdf_next_annot(ctx, annot), ++index) {
            RawAnnotation raw;
            raw.index = index;
            snprintf(raw.type, sizeof(raw.type), "%s", pdf_string_from_annot_type(ctx, pdf_annot_type(ctx, annot)));
            snprintf(raw.author, sizeof(raw.author), "%s", pdf_annot_author(ctx, annot));
            raw.contents = pdf_annot_contents(ctx, annot);
            raw.rect = pdf_bound_annot(ctx, annot);
            raw.modified = pdf_annot_modification_date(ctx, annot);
            raw.flags = pdf_annot_flags(ctx, annot);
            const char *intent = pdf_to_name(ctx, pdf_dict_gets(ctx, pdf_annot_obj(ctx, annot), "IT"));
            raw.dimension = strstr(intent, "Dimension") != nullptr;
            pdf_obj *obj = pdf_annot_obj(ctx, annot);
            raw.object = pdf_to_num(ctx, obj);
            raw.replyTo = pdf_to_num(ctx, pdf_dict_gets(ctx, obj, "IRT"));
            raw.state[0] = 0;
            if (pdf_dict_gets(ctx, obj, "StateModel")) {
                pdf_obj *state = pdf_dict_gets(ctx, obj, "State");
                snprintf(raw.state, sizeof(raw.state), "%s", pdf_is_name(ctx, state) ? pdf_to_name(ctx, state) : pdf_to_text_string(ctx, state));
                if (!raw.state[0]) {
                    snprintf(raw.state, sizeof(raw.state), "None");
                }
            }
            raw.photo = pdf_to_bool(ctx, pdf_dict_gets(ctx, obj, "ArmaPhoto"));
            if (!visit(page, annot, raw)) {
                break;
            }
        }
    }
    fz_always(ctx)
    {
        fz_drop_page(ctx, reinterpret_cast<fz_page *>(page));
    }
    fz_catch(ctx)
    {
        ok = false;
    }
    return ok;
}

bool createNote(fz_context *ctx, pdf_document *document, int pageNumber, fz_point at, const char *text, const char *author)
{
    pdf_page *page = nullptr;
    pdf_annot *annot = nullptr;
    bool ok = true;
    fz_var(page);
    fz_var(annot);
    fz_try(ctx)
    {
        page = pdf_load_page(ctx, document, pageNumber);
        annot = pdf_create_annot(ctx, page, PDF_ANNOT_TEXT);
        // The note icon stands with its top left corner at the point.
        pdf_set_annot_rect(ctx, annot, fz_make_rect(at.x, at.y, at.x + 20, at.y + 20));
        pdf_set_annot_contents(ctx, annot, text);
        pdf_set_annot_author(ctx, annot, author);
        pdf_set_annot_icon_name(ctx, annot, "Comment");
        const float yellow[3] = {1, .82f, 0};
        pdf_set_annot_color(ctx, annot, 3, yellow);
        pdf_set_annot_modification_date(ctx, annot, time(nullptr));
        pdf_update_annot(ctx, annot);
    }
    fz_always(ctx)
    {
        pdf_drop_annot(ctx, annot);
        fz_drop_page(ctx, reinterpret_cast<fz_page *>(page));
    }
    fz_catch(ctx)
    {
        ok = false;
    }
    return ok;
}

bool createDimension(fz_context *ctx, pdf_document *document, int pageNumber, fz_point a, fz_point b, const char *caption, const char *author)
{
    pdf_page *page = nullptr;
    pdf_annot *annot = nullptr;
    bool ok = true;
    fz_var(page);
    fz_var(annot);
    fz_try(ctx)
    {
        page = pdf_load_page(ctx, document, pageNumber);
        annot = pdf_create_annot(ctx, page, PDF_ANNOT_LINE);
        pdf_set_annot_line(ctx, annot, a, b);
        pdf_set_annot_contents(ctx, annot, caption);
        pdf_set_annot_author(ctx, annot, author);
        pdf_dict_puts_drop(ctx, pdf_annot_obj(ctx, annot), "Subj", pdf_new_text_string(ctx, "Pomiar"));
        const float red[3] = {.85f, .1f, .1f};
        pdf_set_annot_color(ctx, annot, 3, red);
        pdf_set_annot_line_ending_styles(ctx, annot, PDF_ANNOT_LE_OPEN_ARROW, PDF_ANNOT_LE_OPEN_ARROW);
        pdf_set_annot_line_caption(ctx, annot, 1);
        pdf_set_annot_border_width(ctx, annot, 0.8f);
        // PDF readers recognise a dimension line by this intent.
        pdf_dict_puts_drop(ctx, pdf_annot_obj(ctx, annot), "IT", pdf_new_name(ctx, "LineDimension"));
        pdf_set_annot_modification_date(ctx, annot, time(nullptr));
        pdf_update_annot(ctx, annot);
    }
    fz_always(ctx)
    {
        pdf_drop_annot(ctx, annot);
        fz_drop_page(ctx, reinterpret_cast<fz_page *>(page));
    }
    fz_catch(ctx)
    {
        ok = false;
    }
    return ok;
}

bool removeAnnotation(fz_context *ctx, pdf_document *document, int pageNumber, int wanted)
{
    pdf_page *page = nullptr;
    bool ok = false;
    fz_var(page);
    fz_var(ok);
    fz_try(ctx)
    {
        page = pdf_load_page(ctx, document, pageNumber);
        int index = 0;
        for (pdf_annot *annot = pdf_first_annot(ctx, page); annot; annot = pdf_next_annot(ctx, annot), ++index) {
            if (index == wanted) {
                pdf_delete_annot(ctx, page, annot);
                ok = true;
                break;
            }
        }
    }
    fz_always(ctx)
    {
        fz_drop_page(ctx, reinterpret_cast<fz_page *>(page));
    }
    fz_catch(ctx)
    {
        ok = false;
    }
    return ok;
}

/** Runs @p change on annotation @p wanted of @p pageNumber. Plain C inside. */
template<typename Change>
bool changeAnnotation(fz_context *ctx, pdf_document *document, int pageNumber, int wanted, Change change)
{
    pdf_page *page = nullptr;
    bool ok = false;
    fz_var(page);
    fz_var(ok);
    fz_try(ctx)
    {
        page = pdf_load_page(ctx, document, pageNumber);
        int index = 0;
        for (pdf_annot *annot = pdf_first_annot(ctx, page); annot; annot = pdf_next_annot(ctx, annot), ++index) {
            if (index == wanted) {
                change(page, annot);
                ok = true;
                break;
            }
        }
    }
    fz_always(ctx)
    {
        fz_drop_page(ctx, reinterpret_cast<fz_page *>(page));
    }
    fz_catch(ctx)
    {
        ok = false;
    }
    return ok;
}

/** Creates an annotation of @p type on @p pageNumber and lets @p fill set it up. */
template<typename Fill>
bool createAnnotation(fz_context *ctx, pdf_document *document, int pageNumber, enum pdf_annot_type type, Fill fill)
{
    pdf_page *page = nullptr;
    pdf_annot *annot = nullptr;
    bool ok = true;
    fz_var(page);
    fz_var(annot);
    fz_try(ctx)
    {
        page = pdf_load_page(ctx, document, pageNumber);
        annot = pdf_create_annot(ctx, page, type);
        // Before filling: any later change makes MuPDF redraw the appearance,
        // which turns a photo stamp into "DRAFT".
        pdf_set_annot_modification_date(ctx, annot, time(nullptr));
        fill(page, annot);
        pdf_update_annot(ctx, annot);
    }
    fz_always(ctx)
    {
        pdf_drop_annot(ctx, annot);
        fz_drop_page(ctx, reinterpret_cast<fz_page *>(page));
    }
    fz_catch(ctx)
    {
        ok = false;
    }
    return ok;
}

/** /OCProperties of the catalog, or null. */
pdf_obj *ocProperties(fz_context *ctx, pdf_document *document)
{
    pdf_obj *root = pdf_dict_gets(ctx, pdf_trailer(ctx, document), "Root");
    return pdf_dict_gets(ctx, root, "OCProperties");
}

bool saveTo(fz_context *ctx, pdf_document *document, const char *path)
{
    bool ok = true;
    fz_try(ctx)
    {
        pdf_write_options options = pdf_default_write_options;
        pdf_save_document(ctx, document, path, &options);
    }
    fz_catch(ctx)
    {
        ok = false;
    }
    return ok;
}

/**
 * Saves @p document to @p path with the default layer configuration set to
 * @p on (one flag per entry of /OCGs), then puts the original back.
 */
bool saveWithLayers(fz_context *ctx, pdf_document *document, const char *path, const int *on, int count)
{
    pdf_obj *properties = ocProperties(ctx, document);
    pdf_obj *config = pdf_dict_gets(ctx, properties, "D");
    pdf_obj *groups = pdf_dict_gets(ctx, properties, "OCGs");
    if (!pdf_is_dict(ctx, config) || !pdf_is_array(ctx, groups)) {
        return saveTo(ctx, document, path);
    }
    pdf_obj *oldOn = pdf_keep_obj(ctx, pdf_dict_gets(ctx, config, "ON"));
    pdf_obj *oldOff = pdf_keep_obj(ctx, pdf_dict_gets(ctx, config, "OFF"));
    pdf_obj *oldBase = pdf_keep_obj(ctx, pdf_dict_gets(ctx, config, "BaseState"));
    bool ok = true;
    fz_try(ctx)
    {
        pdf_obj *onArray = pdf_new_array(ctx, document, count);
        pdf_obj *offArray = pdf_new_array(ctx, document, count);
        const int n = pdf_array_len(ctx, groups);
        for (int i = 0; i < n && i < count; ++i) {
            pdf_array_push(ctx, on[i] ? onArray : offArray, pdf_array_get(ctx, groups, i));
        }
        pdf_dict_puts_drop(ctx, config, "ON", onArray);
        pdf_dict_puts_drop(ctx, config, "OFF", offArray);
        pdf_dict_puts_drop(ctx, config, "BaseState", pdf_new_name(ctx, "ON"));
        pdf_write_options options = pdf_default_write_options;
        pdf_save_document(ctx, document, path, &options);
    }
    fz_catch(ctx)
    {
        ok = false;
    }
    // The working document keeps the file's own layer state.
    fz_try(ctx)
    {
        oldOn ? pdf_dict_puts(ctx, config, "ON", oldOn) : pdf_dict_dels(ctx, config, "ON");
        oldOff ? pdf_dict_puts(ctx, config, "OFF", oldOff) : pdf_dict_dels(ctx, config, "OFF");
        oldBase ? pdf_dict_puts(ctx, config, "BaseState", oldBase) : pdf_dict_dels(ctx, config, "BaseState");
    }
    fz_catch(ctx)
    {
    }
    pdf_drop_obj(ctx, oldOn);
    pdf_drop_obj(ctx, oldOff);
    pdf_drop_obj(ctx, oldBase);
    return ok;
}

fz_document *openDocument(fz_context *ctx, const char *fileName)
{
    fz_document *document = nullptr;
    fz_var(document);
    fz_try(ctx)
    {
        document = fz_open_document(ctx, fileName);
    }
    fz_catch(ctx)
    {
        document = nullptr;
    }
    return document;
}
}

MuPdfStructure::MuPdfStructure(const QString &fileName)
    : m_fileName(fileName)
{
}

MuPdfStructure::~MuPdfStructure()
{
    if (m_context) {
        fz_drop_document(m_context, m_document);
        fz_drop_context(m_context);
    }
}

bool MuPdfStructure::ensureOpen()
{
    if (m_document) {
        return true;
    }
    if (m_failed) {
        return false;
    }
    m_context = fz_new_context(nullptr, nullptr, StoreSize);
    if (m_context) {
        fz_register_document_handlers(m_context);
        // MuPDF reports broken files on stderr; the viewer copes on its own.
        fz_set_warning_callback(m_context, nullptr, nullptr);
        fz_set_error_callback(m_context, nullptr, nullptr);
        m_stamp = stampOf(m_fileName);
        m_document = openDocument(m_context, m_fileName.toLocal8Bit().constData());
    }
    if (!m_document) {
        qCWarning(DolphinDebug) << "MuPDF cannot open" << m_fileName;
        m_failed = true;
    }
    return m_document;
}

std::shared_ptr<const SnapGeometry> MuPdfStructure::geometry(int page)
{
    QMutexLocker locker(&m_mutex);
    SnapGeometry::Builder builder;
    if (ensureOpen()) {
        collectGeometry(m_context, m_document, page, &builder);
    }
    return builder.build();
}

std::optional<SheetScale> MuPdfStructure::viewportScale(int page)
{
    QMutexLocker locker(&m_mutex);
    if (!ensureOpen()) {
        return std::nullopt;
    }
    ViewportMeasure viewports[32];
    const int count = readViewports(m_context, m_document, page, viewports, 32);

    std::optional<SheetScale> best;
    std::optional<SheetScale> paper;
    float bestArea = -1;
    for (int i = 0; i < count; ++i) {
        const ViewportMeasure &viewport = viewports[i];
        // AutoCAD writes the unit as a space: drawing units, in practice millimetres.
        QString unit = QString::fromUtf8(viewport.unit).trimmed();
        if (unit.isEmpty()) {
            unit = QStringLiteral("mm");
        }
        const std::optional<double> mm = MeasureFormat::mmPerUnit(unit);
        if (!mm) {
            continue;
        }
        const double mmPerUnit = viewport.factor * *mm;
        QString label = QString::fromUtf8(viewport.label).trimmed();
        if (label.isEmpty()) {
            label = QStringLiteral("1:") + SheetScale::formatRatio(mmPerUnit / SheetScale::MmPerPoint);
        }
        const SheetScale scale{mmPerUnit, label, ScaleSource::Document};
        // A viewport over the whole sheet at 1:1 is the paper itself — the
        // plan with the real scale is another, smaller viewport.
        if (std::abs(mmPerUnit / SheetScale::MmPerPoint - 1.0) < 0.02) {
            paper = scale;
            continue;
        }
        if (viewport.area > bestArea) {
            bestArea = viewport.area;
            best = scale;
        }
    }
    return best ? best : paper;
}

QList<MuPdfStructure::Layer> MuPdfStructure::layers()
{
    QMutexLocker locker(&m_mutex);
    QList<Layer> out;
    if (!ensureOpen()) {
        return out;
    }
    pdf_document *document = pdf_document_from_fz_document(m_context, m_document);
    if (!document) {
        return out;
    }
    fz_try(m_context)
    {
        pdf_obj *properties = ocProperties(m_context, document);
        pdf_obj *groups = pdf_dict_gets(m_context, properties, "OCGs");
        pdf_obj *config = pdf_dict_gets(m_context, properties, "D");
        pdf_obj *off = pdf_dict_gets(m_context, config, "OFF");
        pdf_obj *on = pdf_dict_gets(m_context, config, "ON");
        const bool baseOff = strcmp(pdf_to_name(m_context, pdf_dict_gets(m_context, config, "BaseState")), "OFF") == 0;
        const int n = pdf_is_array(m_context, groups) ? pdf_array_len(m_context, groups) : 0;
        for (int i = 0; i < n; ++i) {
            pdf_obj *group = pdf_array_get(m_context, groups, i);
            const bool isOff = baseOff ? !pdf_array_contains(m_context, on, group) : pdf_array_contains(m_context, off, group);
            out.append(Layer{QString::fromUtf8(pdf_to_text_string(m_context, pdf_dict_gets(m_context, group, "Name"))), !isOff});
        }
    }
    fz_catch(m_context)
    {
    }
    return out;
}

QList<MuPdfStructure::Annotation> MuPdfStructure::annotations(int onlyPage)
{
    QMutexLocker locker(&m_mutex);
    QList<Annotation> out;
    if (!ensureOpen()) {
        return out;
    }
    pdf_document *document = pdf_document_from_fz_document(m_context, m_document);
    if (!document) {
        return out;
    }
    static const QStringList notComments = {QStringLiteral("Link"),
                                            QStringLiteral("Popup"),
                                            QStringLiteral("Widget"),
                                            QStringLiteral("PrinterMark"),
                                            QStringLiteral("TrapNet"),
                                            QStringLiteral("Watermark"),
                                            QStringLiteral("3D"),
                                            QStringLiteral("Screen"),
                                            QStringLiteral("Movie")};
    const int pages = pageCount(m_context, m_document);
    for (int page = std::max(onlyPage, 0); page < (onlyPage < 0 ? pages : std::min(pages, onlyPage + 1)); ++page) {
        forEachAnnotation(m_context, document, page, [&](pdf_page *, pdf_annot *, const RawAnnotation &raw) {
            Annotation a;
            a.id = (page << 16) | raw.index;
            a.page = page;
            a.type = QString::fromLatin1(raw.type);
            a.author = QString::fromUtf8(raw.author);
            a.contents = QString::fromUtf8(raw.contents);
            a.rect = QRectF(QPointF(raw.rect.x0, raw.rect.y0), QPointF(raw.rect.x1, raw.rect.y1));
            a.modified = raw.modified;
            a.shx = a.author == QLatin1String("AutoCAD SHX Text");
            a.dimension = raw.dimension;
            a.object = raw.object;
            a.replyTo = raw.replyTo;
            a.state = QString::fromLatin1(raw.state);
            a.photo = raw.photo;
            if (!notComments.contains(a.type)) {
                out.append(a);
            }
            return true;
        });
    }
    return out;
}

bool MuPdfStructure::addNote(int page, QPointF at, const QString &text, const QString &author)
{
    QMutexLocker locker(&m_mutex);
    pdf_document *document = ensureOpen() ? pdf_document_from_fz_document(m_context, m_document) : nullptr;
    if (!document || !createNote(m_context, document, page, fz_make_point(at.x(), at.y()), text.toUtf8().constData(), author.toUtf8().constData())) {
        return false;
    }
    m_dirty = true;
    return true;
}

bool MuPdfStructure::addMeasurement(int page, QPointF a, QPointF b, const QString &caption, const QString &author)
{
    QMutexLocker locker(&m_mutex);
    pdf_document *document = ensureOpen() ? pdf_document_from_fz_document(m_context, m_document) : nullptr;
    if (!document
        || !createDimension(m_context,
                            document,
                            page,
                            fz_make_point(a.x(), a.y()),
                            fz_make_point(b.x(), b.y()),
                            caption.toUtf8().constData(),
                            author.toUtf8().constData())) {
        return false;
    }
    m_dirty = true;
    return true;
}

bool MuPdfStructure::deleteAnnotations(QList<int> ids)
{
    QMutexLocker locker(&m_mutex);
    pdf_document *document = ensureOpen() ? pdf_document_from_fz_document(m_context, m_document) : nullptr;
    if (!document) {
        return false;
    }
    // Highest first: ids are positions on the page and shift on deleting.
    std::sort(ids.begin(), ids.end(), std::greater<int>());
    bool deleted = false;
    for (int id : std::as_const(ids)) {
        deleted = removeAnnotation(m_context, document, id >> 16, id & 0xFFFF) || deleted;
    }
    m_dirty = m_dirty || deleted;
    return deleted;
}

bool MuPdfStructure::isDirty()
{
    return m_dirty;
}

MuPdfStructure::Stamp MuPdfStructure::stampOf(const QString &fileName)
{
    struct stat info;
    if (::stat(QFile::encodeName(fileName).constData(), &info) != 0) {
        return {};
    }
    return {quint64(info.st_dev), quint64(info.st_ino), qint64(info.st_size), qint64(info.st_mtim.tv_sec) * 1'000'000'000 + info.st_mtim.tv_nsec};
}

bool MuPdfStructure::changedOnDisk()
{
    QMutexLocker locker(&m_mutex);
    return ensureOpen() && stampOf(m_fileName) != m_stamp;
}

bool MuPdfStructure::save(QString *error, const QString &fileName)
{
    QMutexLocker locker(&m_mutex);
    pdf_document *document = ensureOpen() ? pdf_document_from_fz_document(m_context, m_document) : nullptr;
    if (!document) {
        *error = i18nc("@info", "The file cannot be read.");
        return false;
    }
    const bool original = fileName.isEmpty();
    // A link stays a link: the file it leads to is replaced.
    QString target = original ? QFileInfo(m_fileName).canonicalFilePath() : fileName;
    if (target.isEmpty()) {
        target = m_fileName;
    }
    // Next to the original, then renamed over it: a failed write leaves the
    // original untouched. The open document keeps reading the old file.
    const QString temporary = target + QStringLiteral(".arma-zapis");
    const QByteArray from = QFile::encodeName(temporary);
    const QByteArray to = QFile::encodeName(target);
    if (!saveTo(m_context, document, from.constData())) {
        QFile::remove(temporary);
        *error = i18nc("@info", "Writing into the folder %1 failed.", QFileInfo(target).path());
        return false;
    }
    copyAttributes(QFile::encodeName(m_fileName).constData(), from.constData());
    if (!flushToDisk(from.constData()) || std::rename(from.constData(), to.constData()) != 0) {
        *error = QString::fromLocal8Bit(strerror(errno));
        QFile::remove(temporary);
        return false;
    }
    if (original) {
        m_stamp = stampOf(m_fileName);
    }
    m_dirty = false;
    return true;
}

bool MuPdfStructure::writeRenderCopy(const QString &path, const QList<bool> &layersOn)
{
    QMutexLocker locker(&m_mutex);
    pdf_document *document = ensureOpen() ? pdf_document_from_fz_document(m_context, m_document) : nullptr;
    if (!document) {
        return false;
    }
    std::vector<int> on(layersOn.begin(), layersOn.end());
    return saveWithLayers(m_context, document, QFile::encodeName(path).constData(), on.data(), int(on.size()));
}

bool MuPdfStructure::addReply(int id, const QString &text, const QString &author)
{
    QMutexLocker locker(&m_mutex);
    pdf_document *document = ensureOpen() ? pdf_document_from_fz_document(m_context, m_document) : nullptr;
    if (!document) {
        return false;
    }
    fz_context *ctx = m_context;
    // The parent: its object and rectangle.
    pdf_obj *parent = nullptr;
    fz_rect rect = fz_empty_rect;
    changeAnnotation(ctx, document, id >> 16, id & 0xFFFF, [&](pdf_page *, pdf_annot *annot) {
        parent = pdf_keep_obj(ctx, pdf_annot_obj(ctx, annot));
        rect = pdf_bound_annot(ctx, annot);
    });
    if (!parent) {
        return false;
    }
    const QByteArray textUtf8 = text.toUtf8();
    const QByteArray authorUtf8 = author.toUtf8();
    const bool ok = createAnnotation(ctx, document, id >> 16, PDF_ANNOT_TEXT, [&](pdf_page *, pdf_annot *annot) {
        pdf_set_annot_rect(ctx, annot, rect);
        pdf_set_annot_contents(ctx, annot, textUtf8.constData());
        pdf_set_annot_author(ctx, annot, authorUtf8.constData());
        pdf_obj *obj = pdf_annot_obj(ctx, annot);
        pdf_dict_puts(ctx, obj, "IRT", parent);
        pdf_dict_puts_drop(ctx, obj, "RT", pdf_new_name(ctx, "R"));
        // Replies stay in the thread, not as extra icons on the page.
        pdf_set_annot_flags(ctx, annot, PDF_ANNOT_IS_HIDDEN | PDF_ANNOT_IS_NO_VIEW);
    });
    pdf_drop_obj(ctx, parent);
    m_dirty = m_dirty || ok;
    return ok;
}

bool MuPdfStructure::setResolved(int id, bool resolved, const QString &author)
{
    QMutexLocker locker(&m_mutex);
    pdf_document *document = ensureOpen() ? pdf_document_from_fz_document(m_context, m_document) : nullptr;
    if (!document) {
        return false;
    }
    fz_context *ctx = m_context;
    pdf_obj *parent = nullptr;
    fz_rect rect = fz_empty_rect;
    changeAnnotation(ctx, document, id >> 16, id & 0xFFFF, [&](pdf_page *, pdf_annot *annot) {
        parent = pdf_keep_obj(ctx, pdf_annot_obj(ctx, annot));
        rect = pdf_bound_annot(ctx, annot);
    });
    if (!parent) {
        return false;
    }
    const QByteArray authorUtf8 = author.toUtf8();
    const char *state = resolved ? "Completed" : "None";
    const bool ok = createAnnotation(ctx, document, id >> 16, PDF_ANNOT_TEXT, [&](pdf_page *, pdf_annot *annot) {
        pdf_set_annot_rect(ctx, annot, rect);
        pdf_set_annot_contents(ctx, annot, state);
        pdf_set_annot_author(ctx, annot, authorUtf8.constData());
        pdf_obj *obj = pdf_annot_obj(ctx, annot);
        pdf_dict_puts(ctx, obj, "IRT", parent);
        pdf_dict_puts_drop(ctx, obj, "StateModel", pdf_new_text_string(ctx, "Review"));
        pdf_dict_puts_drop(ctx, obj, "State", pdf_new_text_string(ctx, state));
        pdf_set_annot_flags(ctx, annot, PDF_ANNOT_IS_HIDDEN | PDF_ANNOT_IS_NO_VIEW);
    });
    pdf_drop_obj(ctx, parent);
    m_dirty = m_dirty || ok;
    return ok;
}

bool MuPdfStructure::addRectangle(int page, const QRectF &rect, QRgb color, const QString &text, const QString &author)
{
    QMutexLocker locker(&m_mutex);
    pdf_document *document = ensureOpen() ? pdf_document_from_fz_document(m_context, m_document) : nullptr;
    if (!document) {
        return false;
    }
    fz_context *ctx = m_context;
    const QByteArray textUtf8 = text.toUtf8();
    const QByteArray authorUtf8 = author.toUtf8();
    const QRectF r = rect.normalized();
    const bool ok = createAnnotation(ctx, document, page, PDF_ANNOT_SQUARE, [&](pdf_page *, pdf_annot *annot) {
        constexpr float width = 1.5f;
        pdf_set_annot_rect(ctx, annot, fz_make_rect(r.left() - width, r.top() - width, r.right() + width, r.bottom() + width));
        pdf_set_annot_contents(ctx, annot, textUtf8.constData());
        pdf_set_annot_author(ctx, annot, authorUtf8.constData());
        const float rgb[3] = {qRed(color) / 255.f, qGreen(color) / 255.f, qBlue(color) / 255.f};
        pdf_set_annot_color(ctx, annot, 3, rgb);
        pdf_set_annot_border_width(ctx, annot, width);
    });
    m_dirty = m_dirty || ok;
    return ok;
}

bool MuPdfStructure::addPhoto(int page, QPointF center, const QString &imageFile, const QString &text, const QString &author)
{
    QMutexLocker locker(&m_mutex);
    pdf_document *document = ensureOpen() ? pdf_document_from_fz_document(m_context, m_document) : nullptr;
    if (!document) {
        return false;
    }
    fz_context *ctx = m_context;
    fz_image *image = nullptr;
    fz_try(ctx)
    {
        image = fz_new_image_from_file(ctx, QFile::encodeName(imageFile).constData());
    }
    fz_catch(ctx)
    {
        image = nullptr;
    }
    if (!image) {
        return false;
    }
    const QByteArray textUtf8 = text.toUtf8();
    const QByteArray authorUtf8 = author.toUtf8();
    const bool ok = createAnnotation(ctx, document, page, PDF_ANNOT_STAMP, [&](pdf_page *pdfPage, pdf_annot *annot) {
        // A part of the page width, within limits (points), as in ARMA Files.
        const fz_rect bounds = pdf_bound_page(ctx, pdfPage, FZ_CROP_BOX);
        const float width = std::clamp((bounds.x1 - bounds.x0) * 0.08f, 40.f, 220.f);
        const float height = width * image->h / std::max(image->w, 1);
        // Text first: changing it later makes MuPDF redraw the stamp as "DRAFT".
        pdf_set_annot_contents(ctx, annot, textUtf8.constData());
        pdf_set_annot_author(ctx, annot, authorUtf8.constData());
        pdf_obj *obj = pdf_annot_obj(ctx, annot);
        pdf_dict_puts_drop(ctx, obj, "Subj", pdf_new_text_string(ctx, "Zdjęcie"));
        pdf_dict_puts(ctx, obj, "ArmaPhoto", PDF_TRUE);
        // Not a standard stamp ("Draft" by default), so it is not redrawn as one.
        pdf_set_annot_icon_name(ctx, annot, "Image");
        pdf_update_annot(ctx, annot);
        // The update above sized the stamp for itself; the picture gets its own size.
        pdf_set_annot_rect(ctx, annot, fz_make_rect(center.x() - width / 2, center.y() - height / 2, center.x() + width / 2, center.y() + height / 2));
        pdf_set_annot_stamp_image(ctx, annot, image);
    });
    fz_drop_image(ctx, image);
    m_dirty = m_dirty || ok;
    return ok;
}

bool MuPdfStructure::moveAnnotation(int id, int page, QPointF center)
{
    QMutexLocker locker(&m_mutex);
    pdf_document *document = ensureOpen() ? pdf_document_from_fz_document(m_context, m_document) : nullptr;
    if (!document) {
        return false;
    }
    fz_context *ctx = m_context;
    const int fromPage = id >> 16;
    pdf_obj *moved = nullptr;
    fz_rect current = fz_empty_rect;
    fz_point a{0, 0};
    fz_point b{0, 0};
    bool line = false;
    changeAnnotation(ctx, document, fromPage, id & 0xFFFF, [&](pdf_page *, pdf_annot *annot) {
        moved = pdf_keep_obj(ctx, pdf_annot_obj(ctx, annot));
        current = pdf_bound_annot(ctx, annot);
        if (pdf_annot_type(ctx, annot) == PDF_ANNOT_LINE) {
            pdf_annot_line(ctx, annot, &a, &b);
            line = true;
        }
    });
    if (!moved) {
        return false;
    }
    bool ok = true;
    pdf_page *target = nullptr;
    fz_var(target);
    fz_var(ok);
    fz_try(ctx)
    {
        // The appearance is drawn into /Rect, so moving the rectangle (and
        // the points of a line) moves the whole picture — a photo included.
        // Setting it through MuPDF would redraw the appearance instead.
        const float dx = center.x() - (current.x0 + current.x1) / 2;
        const float dy = center.y() - (current.y0 + current.y1) / 2;
        target = pdf_load_page(ctx, document, page);
        fz_matrix ctm;
        pdf_page_transform(ctx, target, nullptr, &ctm);
        const fz_matrix toPdf = fz_invert_matrix(ctm);
        const fz_rect rect = fz_transform_rect(fz_make_rect(current.x0 + dx, current.y0 + dy, current.x1 + dx, current.y1 + dy), toPdf);
        pdf_dict_puts_drop(ctx, moved, "Rect", pdf_new_rect(ctx, document, rect));
        if (line) {
            const fz_point pa = fz_transform_point(fz_make_point(a.x + dx, a.y + dy), toPdf);
            const fz_point pb = fz_transform_point(fz_make_point(b.x + dx, b.y + dy), toPdf);
            pdf_obj *points = pdf_new_array(ctx, document, 4);
            pdf_array_push_real(ctx, points, pa.x);
            pdf_array_push_real(ctx, points, pa.y);
            pdf_array_push_real(ctx, points, pb.x);
            pdf_array_push_real(ctx, points, pb.y);
            pdf_dict_puts_drop(ctx, moved, "L", points);
        }
        if (fromPage != page) {
            // Over to the annotations of the other page.
            pdf_obj *from = pdf_dict_gets(ctx, pdf_lookup_page_obj(ctx, document, fromPage), "Annots");
            const int index = pdf_array_find(ctx, from, moved);
            if (index >= 0) {
                pdf_array_delete(ctx, from, index);
            }
            pdf_obj *toPage = pdf_lookup_page_obj(ctx, document, page);
            pdf_obj *to = pdf_dict_gets(ctx, toPage, "Annots");
            if (!pdf_is_array(ctx, to)) {
                to = pdf_new_array(ctx, document, 1);
                pdf_dict_puts_drop(ctx, toPage, "Annots", to);
            }
            pdf_array_push(ctx, to, moved);
            pdf_dict_puts(ctx, moved, "P", toPage);
        }
        char date[32];
        const time_t now = time(nullptr);
        strftime(date, sizeof(date), "D:%Y%m%d%H%M%SZ", gmtime(&now));
        pdf_dict_puts_drop(ctx, moved, "M", pdf_new_text_string(ctx, date));
    }
    fz_always(ctx)
    {
        fz_drop_page(ctx, reinterpret_cast<fz_page *>(target));
        pdf_drop_obj(ctx, moved);
    }
    fz_catch(ctx)
    {
        ok = false;
    }
    m_dirty = m_dirty || ok;
    return ok;
}
