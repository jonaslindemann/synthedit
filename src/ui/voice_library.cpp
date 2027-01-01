#include "voice_library.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>

using namespace synth;

namespace {

constexpr int kVersion = 2;

[[noreturn]] void fail(const QSqlError &error)
{
    throw std::runtime_error("voice library: " + error.text().toStdString());
}

QSqlQuery run(const QSqlDatabase &db, const QString &sql, const QVariantList &values = {})
{
    QSqlQuery query(db);
    if (!query.prepare(sql))
        fail(query.lastError());
    for (const auto &v : values)
        query.addBindValue(v);
    if (!query.exec())
        fail(query.lastError());
    return query;
}

// All blocks in the order of the description.
QByteArray toBytes(const Patch &voice)
{
    QByteArray all;
    for (const auto &b : voice.device().blocks)
    {
        const auto &bytes = voice.block(b.id);
        all.append(reinterpret_cast<const char *>(bytes.data()), static_cast<qsizetype>(bytes.size()));
    }
    return all;
}

QByteArray soundOf(const Patch &voice)
{
    auto nameless = voice;
    nameless.setName("");
    return toBytes(nameless);
}

} // namespace

VoiceLibrary::VoiceLibrary(const QString &path, std::shared_ptr<const DeviceDescription> device)
    : connection_(QUuid::createUuid().toString()), device_(std::move(device))
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    db_ = QSqlDatabase::addDatabase("QSQLITE", connection_);
    db_.setDatabaseName(path);
    try
    {
        if (!db_.open())
            fail(db_.lastError());
        createTables();
    } catch (...)
    {
        db_ = {};
        QSqlDatabase::removeDatabase(connection_);
        throw;
    }
}

VoiceLibrary::~VoiceLibrary()
{
    db_ = {}; // removeDatabase wants no other copies
    QSqlDatabase::removeDatabase(connection_);
}

void VoiceLibrary::createTables()
{
    run(db_, "PRAGMA foreign_keys = ON");
    auto query = run(db_, "PRAGMA user_version");
    const int version = query.next() ? query.value(0).toInt() : 0;
    query.finish();
    if (version == kVersion)
        return;
    if (version > kVersion)
        throw std::runtime_error("voice library: made by a newer version of this program");
    transaction([&] {
        if (version < 1)
        {
            // sound: data without the name, to recognise the same voice under another name.
            run(db_, "CREATE TABLE voices (id INTEGER PRIMARY KEY, device TEXT NOT NULL, name TEXT NOT NULL,"
                     " data BLOB NOT NULL, sound BLOB NOT NULL, UNIQUE (device, sound))");
            // Where it was found, and the name it had there. path: empty if in no file.
            run(db_, "CREATE TABLE sources (id INTEGER PRIMARY KEY, voice INTEGER NOT NULL REFERENCES voices"
                     " ON DELETE CASCADE, path TEXT NOT NULL, file TEXT NOT NULL, position INTEGER NOT NULL,"
                     " name TEXT NOT NULL, UNIQUE (voice, path, position))");
        }
        run(db_, "ALTER TABLE voices ADD COLUMN favourite INTEGER NOT NULL DEFAULT 0");
        run(db_, QString("PRAGMA user_version = %1").arg(kVersion));
    });
}

// Does all of the work or nothing.
void VoiceLibrary::transaction(const std::function<void()> &work)
{
    if (!db_.transaction())
        fail(db_.lastError());
    try
    {
        work();
        if (!db_.commit())
            fail(db_.lastError());
    } catch (...)
    {
        db_.rollback();
        throw;
    }
}

// Returns false if the library has this sound already; the source is noted all the same.
bool VoiceLibrary::insert(const Patch &voice, const QString &path, int position)
{
    const auto device = QString::fromStdString(device_->id);
    const auto name = QString::fromStdString(printable(voice.name())).trimmed();
    const auto sound = soundOf(voice);
    const bool isNew = run(db_, "INSERT OR IGNORE INTO voices (device, name, data, sound) VALUES (?, ?, ?, ?)",
                           {device, name.isNull() ? QString("") : name, toBytes(voice), sound})
                           .numRowsAffected() > 0;
    run(db_,
        "INSERT OR IGNORE INTO sources (voice, path, file, position, name)"
        " SELECT id, ?, ?, ?, ? FROM voices WHERE device = ? AND sound = ?",
        {path, QFileInfo(path).fileName(), position, name.isNull() ? QString("") : name, device, sound});
    return isNew;
}

VoiceLibrary::Imported VoiceLibrary::import(const QStringList &paths, const DriverFactory &makeDriver)
{
    QStringList files;
    for (const auto &path : paths)
    {
        if (!QFileInfo(path).isDir())
        {
            files << QFileInfo(path).absoluteFilePath();
            continue;
        }
        QDirIterator it(path, {"*.syx"}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext())
            files << QFileInfo(it.next()).absoluteFilePath();
    }
    files.sort(Qt::CaseInsensitive);

    Imported result;
    transaction([&] {
        for (const auto &path : files)
        {
            std::vector<Patch> voices;
            try
            {
                QFile file(path);
                if (!file.open(QIODevice::ReadOnly))
                    throw std::runtime_error("cannot read");
                const auto content = file.read(1 << 20); // far more than any bank
                voices = decodeVoicesFromAnyDevice(makeDriver, {reinterpret_cast<const std::uint8_t *>(content.data()),
                                                                static_cast<std::size_t>(content.size())});
            } catch (const std::runtime_error &)
            {
                result.skipped << path;
                continue;
            }
            ++result.files;
            for (std::size_t i = 0; i < voices.size(); ++i)
            {
                if (countOutOfRange(voices[i]) > 0)
                    ++result.damaged;
                else if (insert(voices[i], path, voices.size() == 1 ? 0 : static_cast<int>(i) + 1))
                    ++result.added;
                else
                    ++result.known;
            }
        }
    });
    return result;
}

VoiceLibrary::Added VoiceLibrary::add(const Patch &voice)
{
    if (countOutOfRange(voice) > 0)
        throw std::runtime_error("voice library: the voice contains invalid values");
    Added result;
    transaction([&] {
        const auto find = [&] {
            auto query = run(db_, "SELECT id, name FROM voices WHERE device = ? AND sound = ?",
                             {QString::fromStdString(device_->id), soundOf(voice)});
            if (!query.next())
                return false;
            result.id = query.value(0).toLongLong();
            result.name = query.value(1).toString();
            return true;
        };
        if (find())
            return;
        result.isNew = insert(voice, "", 0);
        find();
    });
    return result;
}

void VoiceLibrary::setFavourite(const QList<qint64> &ids, bool favourite)
{
    transaction([&] {
        for (const auto id : ids)
            run(db_, "UPDATE voices SET favourite = ? WHERE id = ?", {favourite ? 1 : 0, id});
    });
}

QString VoiceLibrary::rename(qint64 id, const QString &name)
{
    auto renamed = voice(id);
    renamed.setName(name.trimmed().toStdString());
    const auto stored = QString::fromStdString(printable(renamed.name())).trimmed();
    if (stored.isEmpty())
        throw std::runtime_error("voice library: a voice needs a name");
    transaction([&] {
        run(db_, "UPDATE voices SET name = ?, data = ? WHERE id = ?", {stored, toBytes(renamed), id});
        run(db_, "UPDATE sources SET name = ? WHERE voice = ? AND path = ''", {stored, id}); // in no file
    });
    return stored;
}

void VoiceLibrary::remove(const QList<qint64> &ids)
{
    transaction([&] {
        for (const auto id : ids)
            run(db_, "DELETE FROM voices WHERE id = ?", {id}); // and its sources
    });
}

std::vector<VoiceLibrary::Entry> VoiceLibrary::find(const QString &words, bool onlyFavourites) const
{
    QString sql = "SELECT v.id, v.name, v.favourite, s.path, s.position FROM voices v LEFT JOIN sources s"
                  " ON s.id = (SELECT MIN(id) FROM sources WHERE voice = v.id) WHERE v.device = ?";
    QVariantList values{QString::fromStdString(device_->id)};
    if (onlyFavourites)
        sql += " AND v.favourite";
    for (auto word : words.split(' ', Qt::SkipEmptyParts))
    {
        word.replace('\\', "\\\\").replace('%', "\\%").replace('_', "\\_");
        const QString pattern = '%' + word + '%';
        sql += " AND (v.name LIKE ? ESCAPE '\\' OR EXISTS (SELECT 1 FROM sources x WHERE x.voice = v.id"
               " AND (x.name LIKE ? ESCAPE '\\' OR x.file LIKE ? ESCAPE '\\')))";
        values << pattern << pattern << pattern;
    }
    auto query = run(db_, sql + " ORDER BY v.name COLLATE NOCASE, v.id", values);
    std::vector<Entry> found;
    while (query.next())
        found.push_back({query.value(0).toLongLong(), query.value(1).toString(), query.value(2).toBool(),
                         query.value(3).toString(), query.value(4).toInt()});
    return found;
}

Patch VoiceLibrary::voice(qint64 id) const
{
    auto query = run(db_, "SELECT data FROM voices WHERE id = ?", {id});
    if (!query.next())
        throw std::runtime_error("voice library: no such voice");
    const auto data = query.value(0).toByteArray();
    const std::span all(reinterpret_cast<const std::uint8_t *>(data.constData()),
                        static_cast<std::size_t>(data.size()));
    Patch voice(device_);
    std::size_t at = 0;
    for (const auto &b : device_->blocks)
    {
        if (at + b.size > all.size())
            throw std::runtime_error("voice library: damaged entry");
        voice.setBlock(b.id, all.subspan(at, b.size));
        at += b.size;
    }
    return voice;
}

int VoiceLibrary::count() const
{
    auto query = run(db_, "SELECT COUNT(*) FROM voices WHERE device = ?", {QString::fromStdString(device_->id)});
    return query.next() ? query.value(0).toInt() : 0;
}
