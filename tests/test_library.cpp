// Tests the voice library with a database and files in a temporary folder.
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>

#include <fstream>

#include "fake_tx81z.hpp"
#include "ui/voice_library.hpp"

using namespace synth;

class TestLibrary : public QObject {
    Q_OBJECT

    std::shared_ptr<const DeviceDescription> device_;
    DriverFactory makeDriver_;
    std::unique_ptr<QTemporaryDir> dir_;

    Patch voice(const char *name, int level)
    {
        Patch p(device_);
        p.setName(name);
        p.set("op1.level", level);
        for (const auto *id : {"op1.release", "op2.release", "op3.release", "op4.release"})
            p.set(id, 15);
        return p;
    }
    QString write(const QString &name, const std::vector<Bytes> &messages)
    {
        const auto path = dir_->filePath(name);
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly))
            qFatal("cannot write");
        for (const auto &m : messages)
            file.write(reinterpret_cast<const char *>(m.data()), static_cast<qint64>(m.size()));
        return path;
    }
    QString database()
    {
        return dir_->filePath("data/library.sqlite");
    }
    static QStringList names(const std::vector<VoiceLibrary::Entry> &entries)
    {
        QStringList all;
        for (const auto &e : entries)
            all << e.name;
        return all;
    }

private slots:
    void initTestCase()
    {
        std::ifstream in(TX81Z_JSON);
        device_ = std::make_shared<const DeviceDescription>(DeviceDescription::fromJson(nlohmann::json::parse(in)));
        makeDriver_ = [d = device_](int ch, int) { return std::make_unique<Yamaha4OpDriver>(d, ch); };
    }
    void init()
    {
        dir_ = std::make_unique<QTemporaryDir>();
    }

    void importsAndFinds()
    {
        std::vector<Patch> bank(32, voice("INIT VOICE", 0));
        bank[3] = voice("Slap Bass", 1);
        bank[4] = voice("bass 100%", 2);
        bank[5] = Patch(device_); // impossible release rates
        write("files/sub/Bank.SYX", {FakeTx81z::packBank(bank, 5)});
        write("files/single.syx", makeDriver_(0, 0)->encodeEditBuffer(voice("Organ", 3)));
        write("files/renamed.syx", makeDriver_(0, 0)->encodeEditBuffer(voice("My Organ", 3)));
        write("files/empty.syx", {});
        write("files/readme.txt", {});
        {
            VoiceLibrary library(database(), device_);
            QCOMPARE(library.count(), 0);
            const auto r = library.import({dir_->filePath("files")}, makeDriver_);
            QCOMPARE(r.added, 4); // INIT VOICE, two basses and one organ
            QCOMPARE(r.known, 28 + 1);
            QCOMPARE(r.damaged, 1);
            QCOMPARE(r.files, 3);
            QCOMPARE(r.skipped, QStringList{dir_->filePath("files/empty.syx")});
        }
        VoiceLibrary library(database(), device_); // it is all in the file
        QCOMPARE(library.count(), 4);
        QCOMPARE(names(library.find("")), (QStringList{"bass 100%", "INIT VOICE", "My Organ", "Slap Bass"}));
        QCOMPARE(names(library.find("BASS")), (QStringList{"bass 100%", "Slap Bass"}));
        QCOMPARE(names(library.find(" bass  slap ")), QStringList{"Slap Bass"});
        QCOMPARE(names(library.find("single")), QStringList{"My Organ"}); // by another file it is in
        QCOMPARE(names(library.find("0%")), QStringList{"bass 100%"});
        QCOMPARE(names(library.find("_")), QStringList{});
        QCOMPARE(names(library.find("\\' OR 1=1 --")), QStringList{});

        const auto slap = library.find("slap").front();
        QCOMPARE(slap.path, dir_->filePath("files/sub/Bank.SYX"));
        QCOMPARE(slap.position, 4);
        QVERIFY(differences(library.voice(slap.id), bank[3]).empty());
        QCOMPARE(library.find("organ").front().position, 0);

        const auto again = library.import({dir_->filePath("files")}, makeDriver_);
        QCOMPARE(again.added, 0);
        QCOMPARE(library.count(), 4);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, library.voice(999));
    }

    void organises()
    {
        VoiceLibrary library(database(), device_);
        const auto mine = library.add(voice("Mine", 7));
        QVERIFY(mine.isNew);
        QCOMPARE(mine.name, "Mine");
        const auto same = library.add(voice("Other name", 7));
        QVERIFY(!same.isNew);
        QCOMPARE(same.id, mine.id);
        QCOMPARE(same.name, "Mine");
        QVERIFY(library.find("other").empty());
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, library.add(Patch(device_)));
        const auto second = library.add(voice("Second", 8));
        const auto third = library.add(voice("Third", 9));
        QCOMPARE(library.count(), 3);
        QCOMPARE(library.find("mine").front().path, "");
        QVERIFY(differences(library.voice(mine.id), voice("Mine", 7)).empty());

        library.setFavourite({mine.id, third.id}, true);
        QCOMPARE(names(library.find("", true)), (QStringList{"Mine", "Third"}));
        QCOMPARE(names(library.find("thi", true)), QStringList{"Third"});
        QVERIFY(library.find("mine").front().favourite);
        QVERIFY(!library.find("second").front().favourite);
        library.setFavourite({third.id}, false);
        QCOMPARE(names(library.find("", true)), QStringList{"Mine"});

        // Importing the same sound keeps the entry.
        write("files/mine.syx", makeDriver_(0, 0)->encodeEditBuffer(voice("In file", 7)));
        QCOMPARE(library.import({dir_->filePath("files")}, makeDriver_).known, 1);
        QCOMPARE(names(library.find("file", true)), QStringList{"Mine"});

        // A new name, also in the data, but the sound is still recognised.
        QCOMPARE(library.rename(mine.id, "  Renamed voice "), "Renamed vo");
        QVERIFY(differences(library.voice(mine.id), voice("Renamed vo", 7)).empty());
        QCOMPARE(names(library.find("renamed", true)), QStringList{"Renamed vo"});
        QCOMPARE(names(library.find("file")), QStringList{"Renamed vo"}); // by its name in a file
        QVERIFY(library.find("mine").size() == 1);                        // by the file's name
        QCOMPARE(library.import({dir_->filePath("files")}, makeDriver_).known, 1);
        QCOMPARE(library.add(voice("Mine", 7)).name, "Renamed vo");
        library.rename(second.id, "2nd");
        QVERIFY(library.find("second").empty());
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, library.rename(mine.id, " "));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, library.rename(999, "x"));
        QCOMPARE(names(library.find("")), (QStringList{"2nd", "Renamed vo", "Third"}));

        library.remove({mine.id, second.id});
        QCOMPARE(names(library.find("")), QStringList{"Third"});
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, library.voice(mine.id));
        // Nothing is left of it that a new voice could inherit.
        QCOMPARE(library.import({dir_->filePath("files")}, makeDriver_).added, 1);
        QCOMPARE(names(library.find("mine")), QStringList{"In file"}); // by its file
        QVERIFY(!library.find("mine").front().favourite);
    }

    void upgradesVersion1()
    {
        {
            VoiceLibrary library(database(), device_);
            library.add(voice("Old one", 5));
        }
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", "old");
            db.setDatabaseName(database());
            QVERIFY(db.open());
            QVERIFY(QSqlQuery(db).exec("ALTER TABLE voices DROP COLUMN favourite")); // what version 1 had
            QVERIFY(QSqlQuery(db).exec("PRAGMA user_version = 1"));
        }
        QSqlDatabase::removeDatabase("old");
        for (int i = 0; i < 2; ++i) // upgraded once, then simply opened
        {
            VoiceLibrary library(database(), device_);
            QCOMPARE(names(library.find("", i == 1)), QStringList{"Old one"});
            const auto id = library.find("").front().id;
            QVERIFY(differences(library.voice(id), voice("Old one", 5)).empty());
            library.setFavourite({id}, true);
        }
    }

    void refusesOtherDatabases()
    {
        write("data/library.sqlite", {Bytes(5000, 0x41)});
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, VoiceLibrary(database(), device_));
        QVERIFY(QFile::remove(database())); // and lets go of it
        {
            VoiceLibrary library(database(), device_);
        }
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", "newer");
            db.setDatabaseName(database());
            QVERIFY(db.open());
            QSqlQuery(db).exec("PRAGMA user_version = 3");
        }
        QSqlDatabase::removeDatabase("newer");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, VoiceLibrary(database(), device_));
    }
};

QTEST_GUILESS_MAIN(TestLibrary)
#include "test_library.moc"
