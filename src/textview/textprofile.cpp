/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "textprofile.h"

#include <KLocalizedString>

#include <QFile>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QSet>

namespace
{
const QSet<QString> &codeExtensions()
{
    static const QSet<QString> extensions = {
        QStringLiteral("kt"),   QStringLiteral("kts"),   QStringLiteral("java"),    QStringLiteral("groovy"), QStringLiteral("gradle"),
        QStringLiteral("py"),   QStringLiteral("pyw"),   QStringLiteral("js"),      QStringLiteral("mjs"),    QStringLiteral("cjs"),
        QStringLiteral("ts"),   QStringLiteral("tsx"),   QStringLiteral("jsx"),     QStringLiteral("css"),    QStringLiteral("scss"),
        QStringLiteral("sass"), QStringLiteral("less"),  QStringLiteral("sh"),      QStringLiteral("bash"),   QStringLiteral("zsh"),
        QStringLiteral("fish"), QStringLiteral("sql"),   QStringLiteral("c"),       QStringLiteral("h"),      QStringLiteral("cpp"),
        QStringLiteral("hpp"),  QStringLiteral("cc"),    QStringLiteral("cxx"),     QStringLiteral("cs"),     QStringLiteral("go"),
        QStringLiteral("rs"),   QStringLiteral("php"),   QStringLiteral("rb"),      QStringLiteral("swift"),  QStringLiteral("dart"),
        QStringLiteral("lua"),  QStringLiteral("r"),     QStringLiteral("scala"),   QStringLiteral("clj"),    QStringLiteral("ex"),
        QStringLiteral("exs"),  QStringLiteral("erl"),   QStringLiteral("fs"),      QStringLiteral("vb"),     QStringLiteral("pas"),
        QStringLiteral("asm"),  QStringLiteral("ps1"),   QStringLiteral("bat"),     QStringLiteral("cmd"),    QStringLiteral("vue"),
        QStringLiteral("svelte"), QStringLiteral("tex"), QStringLiteral("graphql"), QStringLiteral("proto"),
    };
    return extensions;
}

const QSet<QString> &textExtensions()
{
    static const QSet<QString> extensions = [] {
        QSet<QString> set = codeExtensions();
        for (const char *e : {"md",   "markdown", "mdown", "mkd",        "json", "jsonc",   "json5", "geojson", "yaml", "yml",     "xml",
                              "xsd",  "xsl",      "plist", "rss",        "html", "htm",     "xhtml", "toml",    "ini",  "cfg",     "conf",
                              "properties", "env", "desktop", "service", "csv",  "tsv",     "log",   "diff",    "patch", "txt",   "nfo",
                              "asc",  "srt",      "vtt",   "sub",        "lrc",  "m3u",     "m3u8"}) {
            set.insert(QString::fromLatin1(e));
        }
        return set;
    }();
    return extensions;
}

const QSet<QString> &namedCode()
{
    static const QSet<QString> names = {QStringLiteral("dockerfile"),
                                        QStringLiteral("containerfile"),
                                        QStringLiteral("makefile"),
                                        QStringLiteral("rakefile"),
                                        QStringLiteral("gemfile"),
                                        QStringLiteral("procfile"),
                                        QStringLiteral("cmakelists.txt")};
    return names;
}

const QSet<QString> &namedConfig()
{
    static const QSet<QString> names = {QStringLiteral(".gitignore"),
                                        QStringLiteral(".gitattributes"),
                                        QStringLiteral(".editorconfig"),
                                        QStringLiteral(".npmrc"),
                                        QStringLiteral(".dockerignore"),
                                        QStringLiteral(".env")};
    return names;
}

QString baseName(const QString &fileName)
{
    return fileName.mid(fileName.lastIndexOf(QLatin1Char('/')) + 1).toLower();
}

QString extensionOf(const QString &name)
{
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    return dot < 0 ? QString() : name.mid(dot + 1);
}
}

bool TextProfile::isTextFile(const QString &fileName, const QString &mimeType)
{
    if (mimeType.startsWith(QLatin1String("text/"))) {
        return true;
    }
    // JSON, XML, YAML, scripts… all inherit text/plain; an Office document
    // ("openxmlformats") does not, it is a ZIP.
    if (!mimeType.isEmpty() && mimeType != QLatin1String("application/octet-stream")) {
        const QMimeType type = QMimeDatabase().mimeTypeForName(mimeType);
        if (type.isValid() && type.inherits(QStringLiteral("text/plain"))) {
            return true;
        }
    }
    const QString name = baseName(fileName);
    if (namedCode().contains(name) || namedConfig().contains(name)) {
        return true;
    }
    const QString extension = extensionOf(name);
    return !extension.isEmpty() && textExtensions().contains(extension);
}

TextProfile TextProfile::of(const QString &fileName)
{
    const QString name = baseName(fileName);
    const QString extension = extensionOf(name);

    // Files without an extension, recognised by name.
    if (namedCode().contains(name)) {
        return {name.toUpper(), Kind::Code, true};
    }
    if (namedConfig().contains(name)) {
        return {name.mid(1).toUpper(), Kind::Data, true};
    }
    auto is = [&extension](std::initializer_list<const char *> list) {
        for (const char *e : list) {
            if (extension == QLatin1String(e)) {
                return true;
            }
        }
        return false;
    };
    if (is({"md", "markdown", "mdown", "mkd"})) {
        return {QStringLiteral("MARKDOWN"), Kind::Markdown, false};
    }
    if (is({"json", "jsonc", "json5", "geojson"})) {
        return {QStringLiteral("JSON"), Kind::Data, true};
    }
    if (is({"yaml", "yml"})) {
        return {QStringLiteral("YAML"), Kind::Data, true};
    }
    if (is({"xml", "xsd", "xsl", "plist", "rss"})) {
        return {QStringLiteral("XML"), Kind::Data, true};
    }
    if (is({"html", "htm", "xhtml"})) {
        return {QStringLiteral("HTML"), Kind::Code, true};
    }
    if (is({"toml", "ini", "cfg", "conf", "properties", "env", "desktop", "service", "csv", "tsv"})) {
        return {extension.toUpper(), Kind::Data, true};
    }
    if (is({"log", "diff", "patch"})) {
        return {extension.toUpper(), Kind::Plain, true};
    }
    if (codeExtensions().contains(extension)) {
        return {extension.toUpper(), Kind::Code, true};
    }
    if (extension.isEmpty() || is({"txt", "nfo", "asc"})) {
        // Empty label: the viewer says "Text" in the user's language.
        return {QString(), Kind::Plain, false};
    }
    return {extension.toUpper(), Kind::Plain, false};
}

QList<OutlineEntry> TextOutline::of(const QString &text, const TextProfile &profile, int limit)
{
    QList<OutlineEntry> entries;
    if (!profile.outlineable()) {
        return entries;
    }
    static const QRegularExpression markdownHeading(QStringLiteral("^(#{1,6})\\s+(.+?)\\s*#*$"));
    // Declarations worth listing. Simple keyword matching on purpose: the
    // viewer opens at once instead of building a syntax tree.
    static const QRegularExpression codeDeclaration(QStringLiteral(
        "^\\s*(?:@\\w+\\s+)*(?:(?:public|private|internal|protected|open|final|abstract|sealed|data|override|suspend|static|export|default|async|inline|pub|virtual)\\s+)*"
        "(class|interface|object|enum|fun|def|func|function|struct|trait|impl|type)\\s+([\\w`<>.]+)"));
    bool fenced = false;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (int index = 0; index < lines.size() && entries.size() < limit; ++index) {
        const QString &line = lines.at(index);
        if (profile.kind == TextProfile::Kind::Markdown) {
            // Inside a code block "#" is a comment, not a heading.
            if (line.trimmed().startsWith(QLatin1String("```"))) {
                fenced = !fenced;
                continue;
            }
            if (fenced) {
                continue;
            }
            const auto match = markdownHeading.match(line);
            if (match.hasMatch()) {
                entries.append({match.captured(2).trimmed(), index, int(match.captured(1).size())});
            }
        } else {
            const auto match = codeDeclaration.match(line);
            if (match.hasMatch()) {
                QString name = match.captured(2);
                name.remove(QLatin1Char('`'));
                entries.append({match.captured(1) + QLatin1Char(' ') + name, index, 1});
            }
        }
    }
    return entries;
}

bool TextReader::looksBinary(const QByteArray &bytes)
{
    if (bytes.isEmpty()) {
        return false;
    }
    if (bytes.startsWith("\xEF\xBB\xBF") || bytes.startsWith("\xFF\xFE") || bytes.startsWith("\xFE\xFF")) {
        return false;
    }
    return bytes.left(8192).contains('\0');
}

QString TextReader::decode(const QByteArray &bytes, QString *encoding)
{
    if (bytes.startsWith("\xEF\xBB\xBF")) {
        *encoding = QStringLiteral("UTF-8");
        return QString::fromUtf8(bytes.mid(3));
    }
    if (bytes.startsWith("\xFF\xFE") || bytes.startsWith("\xFE\xFF")) {
        const bool little = bytes.startsWith("\xFF\xFE");
        *encoding = little ? QStringLiteral("UTF-16LE") : QStringLiteral("UTF-16BE");
        QStringDecoder decoder(little ? QStringDecoder::Utf16LE : QStringDecoder::Utf16BE);
        return decoder.decode(bytes.mid(2));
    }
    // A strict try first: plain UTF-8 decoding does not fail, it replaces bytes,
    // so a CP1250 file would "read" without warning, only unreadably.
    {
        QStringDecoder utf8(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
        const QString text = utf8.decode(bytes);
        if (!utf8.hasError()) {
            *encoding = QStringLiteral("UTF-8");
            return text;
        }
    }
    QStringDecoder cp1250("windows-1250");
    if (cp1250.isValid()) {
        const QString text = cp1250.decode(bytes);
        if (!cp1250.hasError()) {
            *encoding = QStringLiteral("Windows-1250");
            return text;
        }
    }
    // No encoding fits completely — show what can be shown.
    *encoding = QStringLiteral("UTF-8");
    return QString::fromUtf8(bytes);
}

void TextReader::dropCutCharacter(QByteArray *bytes)
{
    // The lead byte of the last character says how long it should be.
    for (qsizetype back = 1; back <= 4 && back <= bytes->size(); ++back) {
        const uchar byte = uchar(bytes->at(bytes->size() - back));
        if ((byte & 0xC0) == 0x80) {
            continue;
        }
        const int length = (byte & 0xE0) == 0xC0 ? 2 : (byte & 0xF0) == 0xE0 ? 3 : (byte & 0xF8) == 0xF0 ? 4 : 1;
        if (length > back) {
            bytes->chop(back);
        }
        return;
    }
}

bool TextReader::detectEncoding(const QString &fileName, QString *encoding, QString *error)
{
    constexpr qint64 pieceSize = 1024 * 1024;
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = i18nc("@info", "The file cannot be read.");
        return false;
    }
    QByteArray bytes = file.read(pieceSize);
    if (looksBinary(bytes)) {
        *error = i18nc("@info", "The file is not text.");
        return false;
    }
    if (bytes.startsWith("\xEF\xBB\xBF") || bytes.startsWith("\xFF\xFE") || bytes.startsWith("\xFE\xFF")) {
        decode(bytes.left(4), encoding);
        return true;
    }
    QStringDecoder cp1250("windows-1250");
    bool utf8 = true;
    bool windows = cp1250.isValid();
    QByteArray piece = bytes;
    while (!piece.isEmpty() && (utf8 || windows)) {
        bytes = file.read(pieceSize);
        if (utf8) {
            // A character cut at the border goes with the next piece.
            QByteArray whole = piece;
            if (!bytes.isEmpty()) {
                dropCutCharacter(&whole);
                bytes.prepend(piece.mid(whole.size()));
            }
            utf8 = whole.isValidUtf8();
            piece = whole;
        }
        if (windows) {
            [[maybe_unused]] const QString text = cp1250.decode(piece);
            windows = !cp1250.hasError();
        }
        piece = bytes;
    }
    *encoding = !utf8 && windows ? QStringLiteral("Windows-1250") : QStringLiteral("UTF-8");
    return true;
}

bool TextReader::readFile(const QString &fileName, TextDocument *document, QString *error, qint64 limit)
{
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = i18nc("@info", "The file cannot be read.");
        return false;
    }
    // Decoded as a whole, not in pieces: a multi-byte character cut at a piece
    // border would fall apart into two replacement characters.
    QByteArray bytes = file.read(limit);
    if (looksBinary(bytes)) {
        *error = i18nc("@info", "The file is not text.");
        return false;
    }
    document->totalBytes = file.size();
    document->truncated = document->totalBytes > limit;
    if (document->truncated) {
        dropCutCharacter(&bytes);
    }
    document->text = decode(bytes, &document->encoding);
    if (document->truncated) {
        // Ends at the last full line, without half a line.
        const qsizetype end = document->text.lastIndexOf(QLatin1Char('\n'));
        if (end > 0) {
            document->text.truncate(end);
        }
    }
    document->lineCount = document->text.isEmpty() ? 0 : int(document->text.count(QLatin1Char('\n'))) + 1;
    return true;
}
