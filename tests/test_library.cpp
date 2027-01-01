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
        makeDriver_ = [d = device_](int ch) { return std::make_unique<Yamaha4OpDriver>(d, ch); };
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
        write("files/single.syx", makeDriver_(0)->encodeEditBuffer(voice("Organ", 3)));
        write("files/renamed.syx", makeDriver_(0)->encodeEditBuffer(voice("My Organ", 3)));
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
            QSqlQuery(db).exec("PRAGMA user_version = 2");
        }
        QSqlDatabase::removeDatabase("newer");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, VoiceLibrary(database(), device_));
    }
};

QTEST_GUILESS_MAIN(TestLibrary)
#include "test_library.moc"
