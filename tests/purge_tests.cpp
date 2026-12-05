#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include <unistd.h>

#include "backend.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QString &contents) {
    QFile file(path);
    const QByteArray bytes = contents.toUtf8();
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QString content(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

int lines(const QString &path) {
    return content(path).count('\n');
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

QQuickItem *popupItem(QObject *popup, const QString &name) {
    auto *root = popup->property("contentItem").value<QQuickItem *>();
    return root ? item(root, name) : nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory + "/calls'\ncat '" + directory + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

// Fake package managers: the list of apps is fixed in files beside them, and
// every removal is written to a file the tests read back.
QString fakePacman(const QString &directory) {
    const QString command = directory + "/pacman";
    write(command,
          "#!/bin/bash\n"
          "if [ \"$1\" = \"-Qi\" ]; then cat '" + directory + "/info.txt'; exit 0; fi\n"
          "if [ \"$1\" = \"-Qqe\" ]; then cat '" + directory + "/explicit.txt'; exit 0; fi\n"
          "if [ \"$1\" = \"-Qo\" ]; then shift; for p in \"$@\"; do "
          "awk -F'|' -v p=\"$p\" '$1==p {print p \" is owned by \" $2 \" 1.0\"}' '" + directory + "/owned.txt'; "
          "done; exit 0; fi\n"
          "exit 1\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QString fakeTool(const QString &directory, const QString &name, const QString &script) {
    const QString command = directory + "/" + name;
    write(command, script);
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QString fakeFlatpak(const QString &directory) {
    const QString command = directory + "/flatpak";
    write(command,
          "#!/bin/bash\n"
          "if [ \"$1\" = \"list\" ]; then cat '" + directory + "/flatpaks.txt'; exit 0; fi\n"
          "if [ \"$1\" = \"install\" ]; then printf '%s\\n' \"$@\" >> '" + directory
              + "/flatpak-installed'; exit 0; fi\n"
          "if [ \"$1\" = \"uninstall\" ]; then printf '%s\\n' \"$@\" >> '" + directory
              + "/flatpak-removed'; sed -i '/^io.github.anil_e.Codd/d' '" + directory + "/flatpaks.txt'; exit 0; fi\n"
          "exit 1\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QString fakePkexec(const QString &directory) {
    const QString command = directory + "/pkexec";
    write(command, "#!/bin/bash\nprintf '%s\\n' \"$@\" >> '" + directory + "/pkexec-called'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

class FakeFilePicker : public FilePicker {
public:
    QString path;
    void openFile(const QString &) override { emit fileSelected(QUrl::fromLocalFile(path)); }
};

// Two Arch apps, one system Flatpak, a hidden entry and a launcher owned by a
// dependency that isn't explicitly installed. Only the first three are shown.
QString setupApps(const QString &directory) {
    const QString apps = directory + "/apps";
    QDir().mkpath(apps);
    write(apps + "/foot.desktop", "[Desktop Entry]\nName=Foot\nExec=foot\nIcon=foot\n");
    write(apps + "/discord.desktop", "[Desktop Entry]\nName=Discord\nExec=discord\n");
    write(apps + "/stremio.desktop", "[Desktop Entry]\nName=Stremio\nExec=flatpak run com.stremio.Stremio\n"
                                     "X-Flatpak=com.stremio.Stremio\n");
    write(apps + "/hidden.desktop", "[Desktop Entry]\nName=Hidden\nExec=hidden\nHidden=true\n");
    write(apps + "/orphan.desktop", "[Desktop Entry]\nName=Orphan\nExec=orphan\n");
    write(directory + "/explicit.txt", "foot\ndiscord\n");
    write(directory + "/owned.txt", apps + "/foot.desktop|foot\n" + apps + "/discord.desktop|discord\n"
                                         + apps + "/orphan.desktop|orphan\n");
    write(directory + "/flatpaks.txt", "com.stremio.Stremio\tsystem\t1.3.0\t134.0 MB\n");
    write(directory + "/info.txt", "Name            : foot\n"
                                   "Version         : 1.28.0-2\n"
                                   "Description     : Fast terminal\n"
                                   "Installed Size  : 812.19 KiB\n"
                                   "Install Date    : Thu 05 Nov 2026 10:16:36 AM IST\n"
                                   "Required By     : discord\n"
                                   "\n"
                                   "Name            : discord\n"
                                   "Version         : 0.0.1\n"
                                   "Description     : Chat client\n"
                                   "Installed Size  : 200 MiB\n"
                                   "Required By     : None\n");
    return apps;
}

// On top of the usual fixture: an AppImage with its launcher (the Exec
// quotes a path containing a space, as real launchers do) and one loose in
// the Applications folder with no launcher at all.
QString setupAppImages(const QString &directory, QString *image, QString *launcher, QString *loose) {
    const QString images = directory + "/Applications";
    QDir().mkpath(images);
    *image = directory + "/My Apps/balenaEtcher-1.19.0.AppImage";
    QDir().mkpath(QFileInfo(*image).absolutePath());
    write(*image, "fake-appimage-bytes");
    *launcher = directory + "/apps/etcher.desktop";
    write(*launcher, "[Desktop Entry]\nName=Balena Etcher\nExec=\"" + *image
                         + "\" --log-level=warn\nComment=Flash OS images\n");
    *loose = images + "/T3-Code-x86_64.AppImage";
    write(*loose, "fake-appimage-bytes");
    return images;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class PurgeTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void backendListsOnlyInstalledGraphicalApps() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        QVERIFY(!apps.isEmpty());
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()));
        QTRY_COMPARE(backend.apps()->rowCount(), 3);
        QCOMPARE(backend.apps()->index(0, 0).data(ApplicationModel::NameRole).toString(), QString("Discord"));
        QCOMPARE(backend.apps()->index(1, 0).data(ApplicationModel::NameRole).toString(), QString("Foot"));
        QCOMPARE(backend.apps()->index(2, 0).data(ApplicationModel::NameRole).toString(), QString("Stremio"));
        QCOMPARE(backend.apps()->index(0, 0).data(ApplicationModel::PackageRole).toString(), QString("discord"));
        QCOMPARE(backend.apps()->index(0, 0).data(ApplicationModel::SourceRole).toInt(), 0);
        QCOMPARE(backend.apps()->index(2, 0).data(ApplicationModel::PackageRole).toString(),
                 QString("com.stremio.Stremio"));
        QCOMPARE(backend.apps()->index(2, 0).data(ApplicationModel::SourceRole).toInt(), 1);
        QCOMPARE(backend.status(), QString("Ready"));
        const QVariantMap foot = backend.details(1);
        QCOMPARE(foot.value("version").toString(), QString("1.28.0-2"));
        QCOMPARE(foot.value("size").toString(), QString("812.19 KiB"));
        QCOMPARE(foot.value("description").toString(), QString("Fast terminal"));
        QCOMPARE(foot.value("requiredBy").toString(), QString("discord"));
        QCOMPARE(foot.value("installed").toString(), QString("Thu 05 Nov 2026 10:16:36 AM IST"));
        const QVariantMap stremio = backend.details(2);
        QCOMPARE(stremio.value("version").toString(), QString("1.3.0"));
        QCOMPARE(stremio.value("size").toString(), QString("134.0 MB"));
        QCOMPARE(stremio.value("installation").toString(), QString("system"));
    }

    void backendResolvesThemeIcons() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        const QString icons = dir.path() + "/icons";
        QVERIFY(QDir().mkpath(icons + "/hicolor/scalable/apps"));
        QVERIFY(write(icons + "/hicolor/scalable/apps/foot.svg", "<svg xmlns=\"http://www.w3.org/2000/svg\"/>"));
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()), icons);
        QTRY_COMPARE(backend.apps()->rowCount(), 3);
        QVERIFY(backend.apps()->index(1, 0).data(ApplicationModel::IconUrlRole).toString().contains("foot.svg"));
        QVERIFY(backend.apps()->index(0, 0).data(ApplicationModel::IconUrlRole).toString().isEmpty());
    }

    void backendListsAppImages() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        QString image, launcher, loose;
        const QString images = setupAppImages(dir.path(), &image, &launcher, &loose);
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()),
                        QString(), images);
        QTRY_COMPARE(backend.apps()->rowCount(), 5);
        QCOMPARE(backend.apps()->index(0, 0).data(ApplicationModel::NameRole).toString(),
                 QString("Balena Etcher"));
        QCOMPARE(backend.apps()->index(0, 0).data(ApplicationModel::SourceRole).toInt(), 2);
        const QVariantMap etcher = backend.details(0);
        QCOMPARE(etcher.value("source").toInt(), 2);
        QCOMPARE(etcher.value("version").toString(), QString("1.19.0"));
        QCOMPARE(etcher.value("package").toString(), QString("balenaEtcher-1.19.0.AppImage"));
        QCOMPARE(etcher.value("appImage").toString(), image);
        QVERIFY(!etcher.value("size").toString().isEmpty());
        QCOMPARE(backend.apps()->index(4, 0).data(ApplicationModel::NameRole).toString(), QString("T3 Code"));
        QCOMPARE(backend.apps()->index(4, 0).data(ApplicationModel::SourceRole).toInt(), 2);
    }

    void backendRemovesAppImageAndItsLauncher() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        QString image, launcher, loose;
        const QString images = setupAppImages(dir.path(), &image, &launcher, &loose);
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()),
                        QString(), images);
        QTRY_COMPARE(backend.apps()->rowCount(), 5);
        backend.remove(0);
        QTRY_VERIFY(!QFileInfo::exists(image));
        QVERIFY(!QFileInfo::exists(launcher));
        QTRY_COMPARE(backend.status(), QString("Removed Balena Etcher"));
    }

    void backendRemovesLooseAppImage() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        QString image, launcher, loose;
        const QString images = setupAppImages(dir.path(), &image, &launcher, &loose);
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()),
                        QString(), images);
        QTRY_COMPARE(backend.apps()->rowCount(), 5);
        backend.remove(4);
        QTRY_VERIFY(!QFileInfo::exists(loose));
        QTRY_COMPARE(backend.status(), QString("Removed T3 Code"));
        QTRY_COMPARE(backend.apps()->rowCount(), 4);
    }

    void backendRemovesLockedAppImageWithPkexec() {
        if (::geteuid() == 0)
            QSKIP("root deletes read-only files anyway");
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        QString image, launcher, loose;
        const QString images = setupAppImages(dir.path(), &image, &launcher, &loose);
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()),
                        QString(), images);
        QTRY_COMPARE(backend.apps()->rowCount(), 5);
        // A folder the user cannot write to: the file cannot unlink directly.
        QVERIFY(QFile::setPermissions(loose, QFile::ReadOwner));
        QVERIFY(QFile::setPermissions(images, QFile::ReadOwner | QFile::ExeOwner));
        backend.remove(4);
        QTRY_VERIFY(lines(dir.filePath("pkexec-called")) > 0);
        const QStringList called = content(dir.filePath("pkexec-called")).split('\n', Qt::SkipEmptyParts);
        QVERIFY(called.contains("rm"));
        QVERIFY(called.contains("-f"));
        QVERIFY(called.contains(loose));
        QTRY_COMPARE(backend.status(), QString("Removed T3 Code"));
        QFile::setPermissions(images, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

    void prepareClassifiesInstallFiles() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        const QString image = dir.path() + "/CoolApp-x86_64.AppImage";
        QVERIFY(write(image, "bytes"));
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()),
                        QString(), dir.path() + "/Applications");
        backend.prepareInstall(image);
        QVERIFY(backend.installPending());
        QCOMPARE(backend.pendingInstall().value("type").toInt(), 0);
        QCOMPARE(backend.pendingInstall().value("name").toString(), QString("CoolApp"));
        QCOMPARE(backend.pendingInstall().value("slug").toString(), QString("coolapp"));
        QVERIFY(backend.pendingInstall().value("destination").toString().endsWith("CoolApp-x86_64.AppImage"));
        backend.cancelInstall();
        QVERIFY(!backend.installPending());

        QVERIFY(write(dir.path() + "/notes.txt", "text"));
        backend.prepareInstall(dir.path() + "/notes.txt");
        QVERIFY(!backend.installPending());
        QCOMPARE(backend.error(), QString("Choose an AppImage, Flatpak or archive file"));
        backend.prepareInstall("");
        QCOMPARE(backend.error(), QString("Drop one file to install it"));
    }

    void installAppImageCopiesAndLaunches() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        const QString image = dir.path() + "/CoolApp-x86_64.AppImage";
        QVERIFY(write(image, "fake-appimage-bytes"));
        const QString images = dir.path() + "/Applications";
        const QString cp = fakeTool(dir.path(), "cp", "#!/bin/bash\ncat \"$1\" > \"$2\"\n");
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()),
                        QString(), images, nullptr, QString(), QString(), cp);
        backend.prepareInstall(image);
        QVERIFY(backend.installPending());
        backend.install();
        QTRY_COMPARE(backend.status(), QString("Installed CoolApp"));
        const QString dest = images + "/CoolApp-x86_64.AppImage";
        QVERIFY(QFileInfo::exists(dest));
        QVERIFY(QFileInfo(dest).isExecutable());
        const QString launcher = apps + "/coolapp.desktop";
        QVERIFY(QFileInfo::exists(launcher));
        QVERIFY(content(launcher).contains("Name=CoolApp"));
        QVERIFY(content(launcher).contains("Exec=" + dest));
        QTRY_COMPARE(backend.apps()->rowCount(), 4);
    }

    void installFlatpakBundleUsesTheUserInstallation() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        const QString bundle = dir.path() + "/com.example.Widget.flatpak";
        QVERIFY(write(bundle, "fake-bundle-bytes"));
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()),
                        QString(), dir.path() + "/Applications");
        backend.prepareInstall(bundle);
        QVERIFY(backend.installPending());
        QCOMPARE(backend.pendingInstall().value("type").toInt(), 1);
        backend.install();
        QTRY_VERIFY(lines(dir.filePath("flatpak-installed")) > 0);
        const QStringList called = content(dir.filePath("flatpak-installed")).split('\n', Qt::SkipEmptyParts);
        QVERIFY(called.contains("install"));
        QVERIFY(called.contains("--user"));
        QVERIFY(called.contains("-y"));
        QVERIFY(called.contains(bundle));
        QTRY_COMPARE(backend.status(), QString("Installed com.example.Widget"));
    }

    void installFlatpakRefUsesFrom() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        const QString ref = dir.path() + "/com.example.Widget.flatpakref";
        QVERIFY(write(ref, "[Flatpak Ref]\nName=com.example.Widget\nBranch=beta\nOrigin=flathub\n"
                           "Runtime=org.freedesktop.Platform\n"));
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()),
                        QString(), dir.path() + "/Applications");
        backend.prepareInstall(ref);
        QVERIFY(backend.installPending());
        QCOMPARE(backend.pendingInstall().value("type").toInt(), 1);
        QCOMPARE(backend.pendingInstall().value("name").toString(), QString("com.example.Widget"));
        backend.install();
        QTRY_VERIFY(lines(dir.filePath("flatpak-installed")) > 0);
        const QStringList called = content(dir.filePath("flatpak-installed")).split('\n', Qt::SkipEmptyParts);
        QVERIFY(called.contains("install"));
        QVERIFY(called.contains("--user"));
        QVERIFY(called.contains("--from"));
        QVERIFY(called.contains(ref));
        QTRY_COMPARE(backend.status(), QString("Installed com.example.Widget"));
    }

    void installReportsProgressAndCancels() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        const QString bundle = dir.path() + "/com.example.Widget.flatpak";
        QVERIFY(write(bundle, "fake-bundle-bytes"));
        const QString slowFlatpak = fakeTool(dir.path(), "slowflatpak", R"(#!/bin/bash
if [ "$1" = "list" ]; then exit 0; fi
printf 'Installing 45%%\n'; sleep 3; printf 'Installing 90%%\n'; sleep 3; exit 0
)");
        Backend backend(apps, fakePacman(dir.path()), slowFlatpak, fakePkexec(dir.path()),
                        QString(), dir.path() + "/Applications");
        backend.prepareInstall(bundle);
        QVERIFY(backend.installPending());
        backend.install();
        QVERIFY(backend.installing());
        QTRY_VERIFY(backend.installProgress() > 0.4);
        QVERIFY(backend.installLog().contains("45%"));
        backend.cancelInstall();
        QTRY_VERIFY(!backend.installing());
        QVERIFY(!backend.installFailed());
        QCOMPARE(backend.status(), QString("Install cancelled"));
    }

    void archiveInstallsAndLaunchesFromItsDesktopEntry() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        const QString archiveRoot = dir.path() + "/purge-apps";
        const QString archive = dir.path() + "/testapp-1.2.3.tar.gz";
        QVERIFY(write(archive, "fake-archive-bytes"));
        const QString tar = fakeTool(dir.path(), "tar", R"(#!/bin/bash
if [ "$1" = "-tf" ]; then printf 'testapp/testapp.desktop\ntestapp/testapp.bin\n'; exit 0; fi
if [ "$1" = "-tvf" ]; then exit 0; fi
if [ "$1" = "-xf" ]; then
  dest=""; prev=""
  for a in "$@"; do if [ "$prev" = "-C" ]; then dest="$a"; fi; prev="$a"; done
  mkdir -p "$dest/testapp"
  printf '[Desktop Entry]\nName=TestApp\nExec=testapp.bin\nIcon=testapp\n' > "$dest/testapp/testapp.desktop"
  printf 'binary' > "$dest/testapp/testapp.bin"; chmod +x "$dest/testapp/testapp.bin"; exit 0
fi
exit 1
)");
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()),
                        QString(), dir.path() + "/Applications", nullptr, tar, QString(), QString(), archiveRoot);
        backend.prepareInstall(archive);
        QTRY_VERIFY(backend.installPending());
        QCOMPARE(backend.pendingInstall().value("type").toInt(), 2);
        QCOMPARE(backend.pendingInstall().value("slug").toString(), QString("testapp"));
        backend.install();
        QTRY_COMPARE(backend.status(), QString("Installed testapp"));
        const QString launcher = apps + "/testapp.desktop";
        QVERIFY(QFileInfo::exists(launcher));
        QVERIFY(content(launcher).contains("Name=TestApp"));
        QVERIFY(content(launcher).contains("Exec=" + archiveRoot + "/testapp/testapp/testapp.bin"));
        QTRY_COMPARE(backend.apps()->rowCount(), 4);
        QCOMPARE(backend.apps()->index(3, 0).data(ApplicationModel::SourceRole).toInt(), 3);
        QCOMPARE(backend.details(3).value("archiveDir").toString(), archiveRoot + "/testapp");
        backend.remove(3);
        QTRY_VERIFY(!QDir(archiveRoot + "/testapp").exists());
        QVERIFY(!QFileInfo::exists(launcher));
        QTRY_COMPARE(backend.status(), QString("Removed TestApp"));
    }

    void archiveRejectsUnsafePaths() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        const QString archiveRoot = dir.path() + "/purge-apps";
        const QString archive = dir.path() + "/evil.tar.gz";
        QVERIFY(write(archive, "fake-archive-bytes"));
        const QString tar = fakeTool(dir.path(), "tar", R"(#!/bin/bash
if [ "$1" = "-tf" ]; then printf '../evil.txt\ntestapp/testapp.bin\n'; exit 0; fi
if [ "$1" = "-tvf" ]; then exit 0; fi
exit 1
)");
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()),
                        QString(), dir.path() + "/Applications", nullptr, tar, QString(), QString(), archiveRoot);
        backend.prepareInstall(archive);
        QTRY_COMPARE(backend.error(), QString("The archive contains unsafe paths"));
        QVERIFY(!backend.installPending());
        QVERIFY(!QDir(archiveRoot + "/evil").exists());
    }

    void userFlatpakGetsLauncherLinkAndLosesItOnRemoval() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        const QString exportsApps = dir.path() + "/exports/applications";
        QVERIFY(QDir().mkpath(exportsApps));
        QVERIFY(write(exportsApps + "/io.github.anil_e.Codd.desktop",
                      "[Desktop Entry]\nName=Codd\nExec=flatpak run io.github.anil_e.Codd\n"
                      "X-Flatpak=io.github.anil_e.Codd\n"));
        QVERIFY(write(dir.path() + "/flatpaks.txt",
                      "com.stremio.Stremio\tsystem\t1.3.0\t134.0 MB\nio.github.anil_e.Codd\tuser\t0.17.0\t27.0 MB\n"));
        Backend backend(apps + ":" + exportsApps, fakePacman(dir.path()), fakeFlatpak(dir.path()),
                        fakePkexec(dir.path()), QString(), dir.path() + "/Applications", nullptr, QString(),
                        QString(), QString(), QString(), exportsApps);
        QTRY_COMPARE(backend.apps()->rowCount(), 4);
        QCOMPARE(backend.apps()->index(0, 0).data(ApplicationModel::NameRole).toString(), QString("Codd"));
        const QString link = apps + "/io.github.anil_e.Codd.desktop";
        QVERIFY(QFileInfo(link).isSymLink());
        QCOMPARE(QFileInfo(link).symLinkTarget(), exportsApps + "/io.github.anil_e.Codd.desktop");

        backend.remove(0);
        QTRY_COMPARE(backend.status(), QString("Removed Codd"));
        QVERIFY(!QFileInfo(link).isSymLink());
        QTRY_COMPARE(backend.apps()->rowCount(), 3);
    }

    void backendFiltersByName() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()));
        QTRY_COMPARE(backend.apps()->rowCount(), 3);
        backend.setQuery("foo");
        QCOMPARE(backend.apps()->rowCount(), 1);
        QCOMPARE(backend.apps()->index(0, 0).data(ApplicationModel::NameRole).toString(), QString("Foot"));
        QCOMPARE(backend.details(0).value("package").toString(), QString("foot"));
        backend.setQuery("");
        QCOMPARE(backend.apps()->rowCount(), 3);
    }

    void backendRemovesAnArchPackageWithPkexec() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()));
        QTRY_COMPARE(backend.apps()->rowCount(), 3);
        backend.remove(1);
        QTRY_VERIFY(lines(dir.filePath("pkexec-called")) > 0);
        const QStringList called = content(dir.filePath("pkexec-called")).split('\n', Qt::SkipEmptyParts);
        QVERIFY(called.contains("-Rns"));
        QVERIFY(called.contains("--noconfirm"));
        QVERIFY(called.contains("foot"));
        QTRY_COMPARE(backend.status(), QString("Removed Foot"));
    }

    void backendRemovesASystemFlatpakWithPkexec() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()));
        QTRY_COMPARE(backend.apps()->rowCount(), 3);
        backend.remove(2);
        QTRY_VERIFY(lines(dir.filePath("pkexec-called")) > 0);
        const QStringList called = content(dir.filePath("pkexec-called")).split('\n', Qt::SkipEmptyParts);
        QVERIFY(called.contains("uninstall"));
        QVERIFY(called.contains("-y"));
        QVERIFY(called.contains("com.stremio.Stremio"));
        QTRY_COMPARE(backend.status(), QString("Removed Stremio"));
    }

    void backendRemovesAUserFlatpakDirectly() {
        QTemporaryDir dir;
        setupApps(dir.path());
        write(dir.filePath("flatpaks.txt"), "com.stremio.Stremio\tuser\t1.3.0\t134.0 MB\n");
        Backend backend(dir.path() + "/apps", fakePacman(dir.path()), fakeFlatpak(dir.path()),
                        fakePkexec(dir.path()));
        QTRY_COMPARE(backend.apps()->rowCount(), 3);
        backend.remove(2);
        QTRY_VERIFY(lines(dir.filePath("flatpak-removed")) > 0);
        const QStringList called = content(dir.filePath("flatpak-removed")).split('\n', Qt::SkipEmptyParts);
        QVERIFY(called.contains("uninstall"));
        QVERIFY(called.contains("com.stremio.Stremio"));
        QVERIFY(!QFileInfo::exists(dir.filePath("pkexec-called")));
    }

    void backendReportsAFailedRemoval() {
        QTemporaryDir dir;
        const QString apps = setupApps(dir.path());
        const QString command = fakePkexec(dir.path());
        write(command, "#!/bin/bash\necho 'target not found' >&2\nexit 3\n");
        QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), command);
        QTRY_COMPARE(backend.apps()->rowCount(), 3);
        backend.remove(1);
        QTRY_COMPARE(backend.status(), QString("Could not remove Foot"));
        QCOMPARE(backend.error(), QString("target not found"));
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                    "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        const QString apps = setupApps(dir.path());
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()));

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *list = item(window->contentItem(), "list");
        QVERIFY(list);
        QTRY_COMPARE(list->property("count").toInt(), 3);
        auto *count = item(window->contentItem(), "count");
        QVERIFY(count);
        QCOMPARE(count->property("text").toString(), QString("3 applications"));
        auto *detailName = item(window->contentItem(), "detailName");
        QVERIFY(detailName);
        QCOMPARE(detailName->property("text").toString(), QString("Discord"));

        // Single keys are off while the search field has the keyboard.
        auto *search = item(window->contentItem(), "search");
        QVERIFY(search);
        QVERIFY(search->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_F);
        QTest::keyClick(window, Qt::Key_O);
        QTest::keyClick(window, Qt::Key_O);
        QCOMPARE(list->property("count").toInt(), 1);
        QCOMPARE(detailName->property("text").toString(), QString("Foot"));
        auto *detailDescription = item(window->contentItem(), "detailDescription");
        QVERIFY(detailDescription);
        QCOMPARE(detailDescription->property("text").toString(), QString("Fast terminal"));
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(list->property("count").toInt(), 3);

        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(list->property("currentIndex").toInt(), 1);
        QCOMPARE(detailName->property("text").toString(), QString("Foot"));

        auto *confirm = window->findChild<QObject *>("confirm");
        QVERIFY(confirm);
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(confirm->property("opened").toBool());
        auto *title = popupItem(confirm, "confirmTitle");
        QVERIFY(title);
        QCOMPARE(title->property("text").toString(), QString("Remove Foot?"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!confirm->property("visible").toBool());
        QVERIFY(!backend.status().startsWith("Removing"));

        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, Qt::Key_F1);
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void windowInstallsFromThePicker() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        const QString apps = setupApps(dir.path());
        const QString images = dir.path() + "/Applications";
        QVERIFY(QDir().mkpath(images));
        const QString image = dir.path() + "/CoolApp-x86_64.AppImage";
        QVERIFY(write(image, "fake-appimage-bytes"));
        FakeFilePicker picker;
        picker.path = image;
        const QString cp = fakeTool(dir.path(), "cp", "#!/bin/bash\ncat \"$1\" > \"$2\"\n");
        Backend backend(apps, fakePacman(dir.path()), fakeFlatpak(dir.path()), fakePkexec(dir.path()),
                        QString(), images, &picker, QString(), QString(), cp);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *list = item(window->contentItem(), "list");
        QVERIFY(list);
        QTRY_COMPARE(list->property("count").toInt(), 3);

        backend.pickInstallFile();
        auto *dialog = window->findChild<QObject *>("installDialog");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        auto *title = popupItem(dialog, "installTitle");
        QVERIFY(title);
        QCOMPARE(title->property("text").toString(), QString("Install CoolApp?"));

        auto *confirm = popupItem(dialog, "confirmInstall");
        QVERIFY(confirm);
        QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
        QTRY_COMPARE(backend.status(), QString("Installed CoolApp"));
        QVERIFY(QFileInfo::exists(images + "/CoolApp-x86_64.AppImage"));
        // Success closes the install popup again by itself.
        QTRY_VERIFY(!dialog->property("opened").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(PurgeTests)
#include "purge_tests.moc"
