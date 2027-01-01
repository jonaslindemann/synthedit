// voice_library.hpp - voices collected from files, in an SQLite database.
// Knows nothing about a particular synth.
#pragma once

#include <QSqlDatabase>
#include <QStringList>

#include <functional>

#include "core/midi_session.hpp"

class VoiceLibrary {
public:
    // Opens or creates the database. All functions throw std::runtime_error.
    VoiceLibrary(const QString &path, std::shared_ptr<const synth::DeviceDescription> device);
    ~VoiceLibrary();
    VoiceLibrary(const VoiceLibrary &) = delete;
    VoiceLibrary &operator=(const VoiceLibrary &) = delete;

    struct Imported {
        int added = 0;
        int known = 0;       // same sound as one in the library, whatever its name
        int damaged = 0;     // left out: voices with impossible values
        int files = 0;       // that had voices
        QStringList skipped; // files without a readable voice
    };
    // Imports files, and all .syx files in folders and their subfolders. All or nothing.
    Imported import(const QStringList &paths, const synth::DriverFactory &makeDriver);

    struct Added {
        qint64 id = 0;
        bool isNew = false; // otherwise the library had this sound, and nothing was changed
        QString name;       // in the library
    };
    // Adds a voice that is in no file. Refuses impossible values.
    Added add(const synth::Patch &voice);
    void setFavourite(const QList<qint64> &ids, bool favourite);
    // Returns the name as stored: without characters that the synth does not have. Files keep
    // their names, and the voice is still found by those.
    QString rename(qint64 id, const QString &name);
    void remove(const QList<qint64> &ids);

    struct Entry {
        qint64 id = 0;
        QString name;
        bool favourite = false;
        QString path;     // the file it was first found in; empty if added without one
        int position = 0; // from 1; 0 if the file has only this voice
    };
    // Voices with all these words in their names or file names, by name.
    std::vector<Entry> find(const QString &words, bool onlyFavourites = false) const;
    synth::Patch voice(qint64 id) const;
    int count() const;

private:
    QString connection_;
    std::shared_ptr<const synth::DeviceDescription> device_;
    QSqlDatabase db_;

    void createTables();
    void transaction(const std::function<void()> &work);
    bool insert(const synth::Patch &voice, const QString &path, int position);
};
