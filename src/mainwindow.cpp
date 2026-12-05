/**********************************************************************
 *  mainwindow.cpp
 **********************************************************************
 * Copyright (C) 2021-2026 MX Authors
 *
 * Authors: Adrian <adrian@mxlinux.org>
 *          Dolphin_Oracle
 *          MX Linux <http://mxlinux.org>
 *
 * This is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this package. If not, see <http://www.gnu.org/licenses/>.
 **********************************************************************/
#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <algorithm>

#include <QDebug>
#include <QDir>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QInputDialog>
#include <QMap>
#include <QPointer>
#include <QRadioButton>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QScreen>
#include <QScrollBar>
#include <QSysInfo>
#include <QTextStream>
#include <QTimer>

#include <cerrno>
#include <cstring>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <vector>

#include "about.h"
#include "apppaths.h"
#include "ui_editshare.h"

MainWindow::MainWindow(QWidget *parent)
    : QDialog(parent),
      ui(new Ui::MainWindow)
{
    ui->setupUi(this);
    setWindowFlags(Qt::Window); // Enable close, minimize, and maximize buttons
    setConnections();

    const QSize &size = this->size();
    if (settings.contains("geometry")) {
        restoreGeometry(settings.value("geometry").toByteArray());
        if (isMaximized()) { // Add option to resize if maximized
            resize(size);
            centerWindow();
        }
    }
    checkSambashareGroup();
#ifdef APPIMAGE_BUILD
    administrativeImage = trustedAppImage(qEnvironmentVariable("APPIMAGE"));
    if (administrativeImage.isEmpty()) {
        const QString message = tr("To manage Samba accounts and services, ask an administrator to install this "
                                   "AppImage under /opt with root ownership and launch the installed copy.");
        QMessageBox::warning(this, tr("Administrative actions unavailable"), message);
        ui->labelUserNotFound->setWordWrap(true);
        ui->labelUserNotFound->setText(message);
        for (auto *button : {ui->pushAddUser, ui->pushRemoveUser, ui->pushUserPassword,
                             ui->pushStartStopSamba, ui->pushEnableDisableSamba}) {
            button->setEnabled(false);
        }
    } else
#endif
    {
        refreshUserList();
    }
    refreshShareList();
    checksamba();
    checkHomesShare();
}

MainWindow::~MainWindow()
{
    settings.setValue("geometry", saveGeometry());
    delete ui;
}

void MainWindow::centerWindow()
{
    const QRect screenGeometry = QApplication::primaryScreen()->geometry();
    move((screenGeometry.width() - width()) / 2, (screenGeometry.height() - height()) / 2);
}

void MainWindow::setConnections()
{
    const auto connectButton = [this](QPushButton* button, void (MainWindow::*slot)()) {
        connect(button, &QPushButton::clicked, this, [this, slot]() {
            if (!commandRunning) {
                (this->*slot)();
            }
        });
    };

    connectButton(ui->pushAbout, &MainWindow::pushAbout_clicked);
    connectButton(ui->pushAddShare, &MainWindow::pushAddShare_clicked);
    connectButton(ui->pushAddUser, &MainWindow::pushAddUser_clicked);
    connectButton(ui->pushEditShare, &MainWindow::pushEditShare_clicked);
    connectButton(ui->pushEnableDisableSamba, &MainWindow::pushEnableDisableSamba_clicked);
    connectButton(ui->pushHelp, &MainWindow::pushHelp_clicked);
    connectButton(ui->pushRemoveShare, &MainWindow::pushRemoveShare_clicked);
    connectButton(ui->pushRemoveUser, &MainWindow::pushRemoveUser_clicked);
    connectButton(ui->pushStartStopSamba, &MainWindow::pushStartStopSamba_clicked);
    connectButton(ui->pushUserPassword, &MainWindow::pushUserPassword_clicked);
}

MainWindow::UserShare MainWindow::displayedShare(const QTreeWidgetItem *item)
{
    return {item->text(0), item->text(1), item->text(2), item->text(3), item->text(4)};
}

bool MainWindow::shareStillMatches(const UserShare &expected)
{
    QList<UserShare> shares;
    QString error;
    const bool complete = readUserShares(&shares, &error);
    // An unrelated broken share can make the listing incomplete.
    if (shares.contains(expected)) {
        return true;
    }
    if (!complete) {
        QMessageBox box(QMessageBox::Critical, tr("Error"),
                        tr("Could not verify the current settings for share '%1'.").arg(expected.name),
                        QMessageBox::Ok, this);
        box.setDetailedText("net usershare info\n\n" + error);
        box.exec();
        return false;
    }
    refreshShareList();
    QMessageBox::warning(this, tr("Share changed"),
                         tr("Share '%1' has changed or was removed. Review the refreshed list before trying again.")
                             .arg(expected.name));
    return false;
}

void MainWindow::addEditShares(EditShare *editshare, const UserShare *original)
{
    // Show the access rows at full width when the screen allows it; a row too
    // wide for the screen, such as a long domain principal, scrolls instead
    auto *scrollUsers = editshare->ui->scrollUsers;
    const int rowsWidth = editshare->ui->frameUsers->minimumSizeHint().width()
                          + scrollUsers->verticalScrollBar()->sizeHint().width();
    const int maxWidth = editshare->screen()->availableGeometry().width() * 3 / 4;
    scrollUsers->setMinimumWidth(std::min(rowsWidth, maxWidth));
    editshare->adjustSize();
    for (;;) {
        if (editshare->exec() != QDialog::Accepted) {
            return;
        }
        const QString name = editshare->ui->textShareName->text();
        if (original || name.isEmpty()) {
            break;
        }
        // net usershare add replaces a share of the same name, so ask Samba
        // on each attempt; share names are case-insensitive
        QList<UserShare> shares;
        QString error;
        if (!readUserShares(&shares, &error)) {
            QMessageBox box(QMessageBox::Critical, tr("Error"),
                            tr("Could not check whether a share named '%1' already exists, so it was not added.")
                                .arg(name),
                            QMessageBox::Ok, this);
            box.setDetailedText("net usershare info\n\n" + error);
            box.exec();
            return;
        }
        const bool exists = std::any_of(shares.cbegin(), shares.cend(), [&name](const UserShare &share) {
            return share.name.compare(name, Qt::CaseInsensitive) == 0;
        });
        if (!exists) {
            break;
        }
        QMessageBox::warning(this, tr("Warning"),
                             tr("A share named '%1' already exists. Choose another name or edit the existing share.")
                                 .arg(name));
    }

    const QString shareName = editshare->ui->textShareName->text();
    const QString sharePath = editshare->ui->textSharePath->text();
    const QString comment = editshare->ui->textComment->text();
    const QString guestOK = editshare->ui->comboGuestOK->currentText() == tr("Yes") ? "guest_ok=y" : "guest_ok=n";

    if (shareName.isEmpty()) {
        QMessageBox::critical(this, tr("Error"), tr("Error, could not add share. Empty share name"));
        return;
    }

    if (!QFileInfo::exists(sharePath)) {
        QMessageBox::critical(this, tr("Error"), tr("Path: %1 does not exist.").arg(sharePath));
        return;
    }

    const QStringList permissions = editshare->permissions();

    if (permissions.isEmpty()) {
        QMessageBox::critical(this, tr("Error"), tr("Please set access for at least one user."));
        return;
    }

    const QStringList args {"usershare",
                            "add",
                            shareName,
                            sharePath,
                            comment.isEmpty() ? "" : comment,
                            permissions.join(','),
                            guestOK};

    if (original && !shareStillMatches(*original)) {
        return;
    }
    if (run("net", args) != 0) {
        QMessageBox::critical(
            this, tr("Error"),
            tr("Could not add share. Error message:\n\n%1").arg(QString(proc.readAllStandardError())));
        return;
    }

    refreshShareList();
}

// Reads the Samba accounts and their SIDs
bool MainWindow::readSambaUsers(QMap<QString, QString> *users)
{
    users->clear();
    if (runSambaHelper() != 0) {
        return false;
    }
    const QStringList output = QString::fromLocal8Bit(proc.readAllStandardOutput()).split('\n', Qt::SkipEmptyParts);
    for (const QString &line : output) {
        const QString name = line.section(':', 0, 0).trimmed();
        if (!name.isEmpty()) {
            users->insert(name, line.section(':', 1).trimmed());
        }
    }
    return true;
}

void MainWindow::selectedAccountChanged(const QString &user)
{
    refreshUserList();
    QMessageBox::warning(this, tr("Account changed"),
                         tr("The selected Samba account for '%1' has changed or was removed. "
                            "Review the refreshed list before trying again.").arg(user));
}

void MainWindow::buildUserList(EditShare *editshare)
{
    auto *layout = editshare->ui->frameUsers->layout();
    // Offer the Samba accounts shown in the Users tab; principals that only
    // appear in an existing ACL are added when the share is loaded.
#ifdef APPIMAGE_BUILD
    if (administrativeImage.isEmpty()) {
        editshare->ui->label->setText(tr("Account listing is unavailable. You can set access for Everyone "
                                         "and edit rules already on this share."));
        editshare->ui->label->setWordWrap(true);
    }
#endif
    QStringList userList {"Everyone"};
    for (int i = 0; i < ui->listWidgetUsers->count(); ++i) {
        const QString user = ui->listWidgetUsers->item(i)->text();
        if (!user.isEmpty() && !userList.contains(user)) {
            userList << user;
        }
    }

    for (const QString &user : userList) {
        editshare->addUser(user);
    }

    layout->addItem(new QSpacerItem(0, 10, QSizePolicy::Ignored, QSizePolicy::Expanding));
}

// Reads the current usershare definitions from Samba. On failure, shares
// still holds whatever could be read.
bool MainWindow::readUserShares(QList<UserShare> *shares, QString *error)
{
    shares->clear();
    const int result = run("net", {"usershare", "info"});
    const QString output = proc.readAllStandardOutput().trimmed();
    const QString errors = QString::fromLocal8Bit(proc.readAllStandardError()).trimmed();

    if (result != -1 && !output.isEmpty()) {
        for (const QString &block : output.split("\n\n")) {
            QStringList lines = block.split('\n');
            if (lines.size() < 5) {
                continue;
            }
            lines.first().remove(QRegularExpression("^\\[")).remove(QRegularExpression("]$"));
            lines[1].remove(QRegularExpression("^path="));
            lines[2].remove(QRegularExpression("^comment="));
            lines[3].remove(QRegularExpression("^usershare_acl=")).remove(QRegularExpression(",$"));
            lines[4].remove(QRegularExpression("^guest_ok="));
            shares->append({lines.at(0), lines.at(1), lines.at(2), lines.at(3), lines.at(4)});
        }
    }

    if (result != 0) {
        *error = !errors.isEmpty() ? errors
               : result == -1     ? proc.errorString()
                                  : tr("Command exited with status %1.").arg(result);
        return false;
    }
    // The exit status reflects only the last share read, so look for errors
    // about the others too; a listing missing a share is not complete. Files
    // skipped for a bad name or type can never be shares, so they do not count.
    const QStringList errorLines = errors.split('\n');
    if (std::any_of(errorLines.cbegin(), errorLines.cend(), [](const QString &line) {
            return line.startsWith("info_fn:") || line.startsWith("get_share_list: can't lstat");
        })) {
        *error = errors;
        return false;
    }
    return true;
}

void MainWindow::refreshShareList()
{
    ui->treeWidgetShares->clear();
    ui->labelSambaSharesFound->hide();

    QList<UserShare> shares;
    QString details;
    if (!readUserShares(&shares, &details)) {
        QMessageBox box(QMessageBox::Critical, tr("Error"), tr("Error listing shares"), QMessageBox::Ok, this);
        box.setInformativeText(tr("Could not read Samba usershares. Shares defined in /etc/samba/smb.conf "
                                  "are managed separately and are not listed here."));
        box.setDetailedText("net usershare info\n\n" + details);
        box.exec();
    } else if (shares.isEmpty()) {
        ui->labelSambaSharesFound->show();
        return;
    }

    for (const UserShare &share : std::as_const(shares)) {
        ui->treeWidgetShares->insertTopLevelItem(
            0, new QTreeWidgetItem({share.name, share.path, share.comment, share.acl, share.guestOk}));
    }

    for (int i = 0; i < ui->treeWidgetShares->columnCount(); ++i) {
        ui->treeWidgetShares->resizeColumnToContents(i);
    }

    connect(ui->treeWidgetShares, &QTreeWidget::itemDoubleClicked, this, &MainWindow::pushEditShare_clicked, Qt::UniqueConnection);
}

void MainWindow::refreshUserList()
{
    ui->listWidgetUsers->clear();
    ui->labelUserNotFound->hide();

    QMap<QString, QString> users;
    if (!readSambaUsers(&users)) {
        QMessageBox::critical(this, tr("Error"), tr("Error listing users"));
    }
    if (users.isEmpty()) {
        ui->labelUserNotFound->show();
    } else {
        for (auto it = users.cbegin(); it != users.cend(); ++it) {
            auto *item = new QListWidgetItem(it.key(), ui->listWidgetUsers);
            item->setData(Qt::UserRole, it.value());
        }
    }
}

int MainWindow::runSambaHelper(const QStringList &args, const QByteArray &input)
{
    QStringList command = args;
#ifdef APPIMAGE_BUILD
    command.prepend(args.isEmpty() ? "--list-samba-users" : "--manage-samba");
    const QString image = trustedAppImage(administrativeImage);
    if (image.isEmpty() || image != administrativeImage) {
        return -1;
    }
    command.prepend(image);
#else
    command.prepend(args.isEmpty() ? "/usr/lib/mx-samba-config/mx-samba-config-list-users"
                                   : "/usr/lib/mx-samba-config/mx-samba-config-lib");
#endif
    return run("pkexec", command, input);
}

/* Convenience function for running an external command that takes a considerable amount of time
 *  -- returns when the process ends, but doesn't freeze the GUI (can update progress bars, etc)
 * For quick commands system() calls are probably more efficient, GUI freezes
 * For non-blocking commands proc.start() */
int MainWindow::run(const QString &cmd, const QStringList &args, const QByteArray &input)
{
    if (commandRunning) {
        return -1;
    }
    QScopedValueRollback<bool> commandGuard(commandRunning, true);
    const bool wasEnabled = isEnabled();
    const bool hadExplicitCursor = testAttribute(Qt::WA_SetCursor);
    const QCursor previousCursor = cursor();
    const QPointer<QWidget> previousFocus = QApplication::focusWidget();
    bool disabledForCommand = false;
    const auto restoreUi = qScopeGuard([this, wasEnabled, hadExplicitCursor, previousCursor, previousFocus,
                                      &disabledForCommand]() {
        setEnabled(wasEnabled);
        if (hadExplicitCursor) {
            setCursor(previousCursor);
        } else {
            unsetCursor();
        }
        if (disabledForCommand && previousFocus && previousFocus->isEnabled() && previousFocus->isVisible()) {
            previousFocus->setFocus();
        }
    });
    setCursor(QCursor(Qt::BusyCursor));
    QEventLoop loop;
    QTimer disableTimer(&loop);
    disableTimer.setSingleShot(true);
    connect(&disableTimer, &QTimer::timeout, this, [this, wasEnabled, &disabledForCommand]() {
        if (proc.state() != QProcess::NotRunning) {
            disabledForCommand = wasEnabled;
            setEnabled(false);
        }
    });
    connect(&proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), &loop, &QEventLoop::quit);
    const QIODevice::OpenMode mode = input.isEmpty() ? QIODevice::ReadOnly : QIODevice::ReadWrite;
    proc.start(cmd, args, mode);
    if (!proc.waitForStarted()) {
        return -1;
    }
    disableTimer.start(150);
    if (!input.isEmpty()) {
        proc.write(input);
        proc.closeWriteChannel();
    }
    if (proc.state() != QProcess::NotRunning) {
        loop.exec();
    }
    return proc.exitStatus() == QProcess::NormalExit ? proc.exitCode() : -1;
}

// The [homes] section in smb.conf exports each Samba user's home folder to
// that user. It is not a usershare, so it never shows in the share list.
void MainWindow::checkHomesShare()
{
    // A section with "available = no", set there or in [global], exports nothing
    if (run("testparm", {"-s", "--section-name=homes", "--parameter-name=available"}) != 0
        || QString::fromLocal8Bit(proc.readAllStandardOutput()).trimmed().compare("Yes", Qt::CaseInsensitive) != 0) {
        return;
    }
    if (run("testparm", {"-s", "--section-name=homes", "--parameter-name=read only"}) != 0) {
        return;
    }
    const bool readOnly = QString::fromLocal8Bit(proc.readAllStandardOutput()).trimmed().compare("No", Qt::CaseInsensitive) != 0;
    const QString host = QSysInfo::machineHostName().section('.', 0, 0);
    ui->labelHomesNote->setText(
        (readOnly ? tr("Each Samba user can also open their own home folder, read-only, as \\\\%1\\<user name>.")
                  : tr("Each Samba user can also open their own home folder, with write access, as \\\\%1\\<user name>."))
            .arg(host)
        + ' ' + tr("This is set by the [homes] section in /etc/samba/smb.conf."));
    ui->labelHomesNote->show();
}

// The name Samba qualifies local accounts with in ACLs, e.g. "MX" in "MX\adrian"
QString MainWindow::netbiosName()
{
    if (run("testparm", {"-s", "--parameter-name=netbios name"}) == 0) {
        const QString configuredName = QString::fromLocal8Bit(proc.readAllStandardOutput()).trimmed();
        if (!configuredName.isEmpty()) {
            return configuredName;
        }
    }
    return QSysInfo::machineHostName().section('.', 0, 0).left(15).toUpper();
}

// Samba uses the group owner of the configured usershare directory. A session
// keeps the supplementary groups it started with until the next login.
void MainWindow::checkSambashareGroup()
{
    const auto fail = [this](const QString &text) {
        QMessageBox::critical(this, tr("Error"), text);
        exit(EXIT_FAILURE);
    };
    // error is 0 when the call gives no specific reason
    const auto lookupFailed = [&fail](const QString &step, int error) {
        fail(tr("Could not check membership of the group used to share folders.")
             + "\n\n" + step + (error != 0 ? ": " + QString::fromLocal8Bit(strerror(error)) : QString()));
    };
    // Quoted for a shell, as one argument
    const auto shellQuote = [](const QString &text) { return '\'' + QString(text).replace('\'', "'\\''") + '\''; };

    if (run("testparm", {"-s", "--skip-logic-checks", "--parameter-name=usershare path"}) != 0) {
        fail(tr("Could not read the configured Samba usershare path.") + "\n\n"
             + QString::fromLocal8Bit(proc.readAllStandardError()).trimmed());
        return;
    }
    const QString path = QString::fromLocal8Bit(proc.readAllStandardOutput()).trimmed();
    if (!QDir::isAbsolutePath(path)) {
        fail(tr("Set 'usershare path' in smb.conf to the absolute path of the usershare directory."));
        return;
    }
    const QByteArray directoryPath = QFile::encodeName(path);
    struct stat directory {};
    if (stat(directoryPath.constData(), &directory) != 0) {
        const int error = errno;
        if (error == ENOENT) {
            fail(tr("The configured usershare directory '%1' does not exist. Ask an administrator to create it "
                    "with root ownership, the group intended for sharing, and mode 1770.").arg(path));
        } else {
            lookupFailed(path, error);
        }
        return;
    }
    if (!S_ISDIR(directory.st_mode)) {
        fail(tr("The configured usershare path '%1' must be a directory.").arg(path));
        return;
    }

    // A filesystem ACL can grant access independently of the owning group.
    if (access(directoryPath.constData(), W_OK | X_OK) == 0) {
        return;
    }
    const gid_t shareGid = directory.st_gid;
    const int sessionCount = getgroups(0, nullptr);
    std::vector<gid_t> sessionGroups(std::max(sessionCount, 0));
    if (sessionCount < 0 || (sessionCount > 0 && getgroups(sessionCount, sessionGroups.data()) < 0)) {
        lookupFailed("getgroups", errno);
        return;
    }
    if (getegid() == shareGid || std::ranges::find(sessionGroups, shareGid) != sessionGroups.end()) {
        return;
    }

    if (shareGid == 0 || !(directory.st_mode & S_IWGRP)) {
        fail(tr("Ask an administrator to check the sharing group and group write access on '%1'.").arg(path));
        return;
    }
    std::vector<char> buffer(4096);
    group groupEntry {};
    group *shareGroup = nullptr;
    int error;
    while ((error = getgrgid_r(shareGid, &groupEntry, buffer.data(), buffer.size(), &shareGroup)) == ERANGE) {
        buffer.resize(buffer.size() * 2);
    }
    if (error || !shareGroup) {
        lookupFailed(tr("Group lookup for GID %1 on %2").arg(shareGid).arg(path), error);
        return;
    }
    const QString groupName = QString::fromLocal8Bit(shareGroup->gr_name);
    passwd accountEntry {};
    passwd *account = nullptr;
    while ((error = getpwuid_r(getuid(), &accountEntry, buffer.data(), buffer.size(), &account)) == ERANGE) {
        buffer.resize(buffer.size() * 2);
    }
    const bool accountFound = error == 0 && account;
    const QByteArray userName = accountFound ? QByteArray(account->pw_name) : QByteArray();
    const gid_t primaryGid = accountFound ? account->pw_gid : 0;

    if (!accountFound) {
        lookupFailed("getpwuid_r", error);
        return;
    }
    int count = 64;
    std::vector<gid_t> accountGroups(count);
    if (getgrouplist(userName.constData(), primaryGid, accountGroups.data(), &count) < 0) {
        accountGroups.resize(count);
        if (getgrouplist(userName.constData(), primaryGid, accountGroups.data(), &count) < 0) {
            lookupFailed("getgrouplist", 0);
            return;
        }
    }
    accountGroups.resize(count);

    if (std::ranges::find(accountGroups, shareGid) != accountGroups.end()) {
        fail(tr("Your account belongs to the '%1' sharing group, but this session does not. "
                "Log out and log back in, then start MX Samba Config again.").arg(groupName));
    } else {
        fail(tr("Your account needs membership in the '%1' group to share folders through %2. "
                "An administrator can add it with the following command.").arg(groupName, path)
             + "\n\nsudo usermod -aG " + shellQuote(groupName) + " -- " + shellQuote(QString::fromLocal8Bit(userName)) + "\n\n"
             + tr("Then log out and log back in, and start MX Samba Config again."));
    }
}

// Debian names the Samba services smbd and nmbd, Arch names them smb and nmb.
// The helper picks the units it controls by the same rule.
QString MainWindow::sambaUnit()
{
    // A unit file, not a mask (a link to /dev/null)
    const auto unitExists = [](const QString &unit) {
        for (const char *dir : {"/etc/systemd/system", "/usr/lib/systemd/system", "/lib/systemd/system"}) {
            if (QFileInfo(QString::fromLatin1(dir) + '/' + unit).isFile()) {
                return true;
            }
        }
        return false;
    };
    if (!QFileInfo("/etc/init.d/smbd").isFile() && !unitExists("smbd.service") && unitExists("smb.service")) {
        return QStringLiteral("smb");
    }
    return QStringLiteral("smbd");
}

void MainWindow::checksamba()
{
    const QString sambaPath = "/usr/sbin/smbd";
    if (!QFileInfo::exists(sambaPath)) {
        QMessageBox::critical(this, tr("Error"), tr("Samba is not installed"));
        return;
    }

    auto updateUI = [this](bool isRunning, bool enabled) {
        ui->pushStartStopSamba->setText(isRunning ? tr("Sto&p Samba") : tr("Star&t Samba"));
        ui->textSambaStatus->setText(isRunning ? tr("Samba is running") : tr("Samba is not running"));
        ui->textServiceStatus->setText(enabled ? tr("Samba autostart is enabled") : tr("Samba autostart is disabled"));
        ui->pushEnableDisableSamba->setText(enabled ? tr("&Disable Automatic Samba Startup")
                                                    : tr("E&nable Automatic Samba Startup"));
    };

    bool isRunning = (run("pgrep", {"smbd"}) == 0);

    bool enabled = false;
    if (run("grep", {"-q", "systemd", "/proc/1/comm"}) == 0) {
        QProcess isEnabled;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("LANG", "C");
        isEnabled.setProcessEnvironment(env);
        isEnabled.start("systemctl", {"is-enabled", smbUnit});
        isEnabled.waitForFinished();
        QByteArray state = isEnabled.readAllStandardOutput().trimmed();
        if (state == "masked-runtime") {
            // Read the persistent settings hidden by this boot's mask.
            env.insert("SYSTEMD_UNIT_PATH", "/etc/systemd/system:/usr/local/lib/systemd/system:"
                                            "/usr/lib/systemd/system:/lib/systemd/system");
            isEnabled.setProcessEnvironment(env);
            isEnabled.start("systemctl", {"--root=/", "is-enabled", smbUnit});
            isEnabled.waitForFinished();
            state = isEnabled.readAllStandardOutput().trimmed();
        }
        enabled = state == "enabled";
    } else {
        // Disabled services keep K links, so look for an S link in the
        // multi-user runlevels
        for (const QString runlevel : {"2", "3", "4", "5"}) {
            if (!QDir("/etc/rc" + runlevel + ".d").entryList({"S??" + smbUnit}, QDir::Files | QDir::System).isEmpty()) {
                enabled = true;
                break;
            }
        }
    }

    updateUI(isRunning, enabled);
}

// Runs a privileged service action and shows its error, if any
bool MainWindow::runServiceAction(const QString &action, const QString &failureMessage)
{
    const int result = runSambaHelper({action});
    // pkexec exits with 126 when the user dismisses the authentication dialog
    if (result == 0 || result == 126) {
        return result == 0;
    }
    QMessageBox box(QMessageBox::Critical, tr("Error"), failureMessage, QMessageBox::Ok, this);
    const QString details = QString::fromLocal8Bit(proc.readAllStandardError()).trimmed();
    if (!details.isEmpty()) {
        box.setDetailedText(details);
    }
    box.exec();
    return false;
}

void MainWindow::disablesamba()
{
    runServiceAction("disablesamba", tr("Could not disable automatic Samba startup."));
}

void MainWindow::enablesamba()
{
    runServiceAction("enablesamba", tr("Could not enable automatic Samba startup."));
}

void MainWindow::startsamba()
{
    runServiceAction("startsamba", tr("Could not start Samba."));
}

void MainWindow::stopsamba()
{
    runServiceAction("stopsamba", tr("Could not stop Samba."));
}

void MainWindow::pushEnableDisableSamba_clicked()
{
    if (ui->pushEnableDisableSamba->text() == tr("E&nable Automatic Samba Startup")) {
        enablesamba();
    } else {
        disablesamba();
    }
    checksamba();
}

void MainWindow::pushStartStopSamba_clicked()
{
    if (ui->pushStartStopSamba->text() == tr("Star&t Samba")) {
        startsamba();
    } else {
        stopsamba();
    }

    checksamba();
    refreshShareList();
    refreshUserList();
}

void MainWindow::pushAbout_clicked()
{
    hide();
    displayAboutMsgBox(
        this,
        tr("About %1").arg(tr("MX Samba Config")),
        R"(<p align="center"><b><h2>MX Samba Config</h2></b></p><p align="center">)" + tr("Version: ")
            + QApplication::applicationVersion() + "</p><p align=\"center\"><h3>"
            + tr("Program for configuring Samba shares and users.")
            + R"(</h3></p><p align="center"><a href="http://mxlinux.org">http://mxlinux.org</a><br /></p><p align="center">)"
            + tr("Copyright (c) MX Linux") + "<br /><br /></p>",
        docPath(QStringLiteral("license.html")), tr("%1 License").arg(windowTitle()));
    show();
}

void MainWindow::pushHelp_clicked()
{
    displayDoc(this, docPath(QStringLiteral("mx-samba-config.html")), tr("%1 Help").arg(windowTitle()), true);
}

void MainWindow::pushRemoveUser_clicked()
{
    const auto selectedItems = ui->listWidgetUsers->selectedItems();
    if (selectedItems.isEmpty()) {
        return;
    }
    const QString user = selectedItems.first()->text();

    // Find shares whose ACL lists the account by its SID, which Samba shows
    // when it cannot resolve the name, or, while the account exists, by its
    // local name, plain or qualified with the local NetBIOS name; domain
    // accounts and other SIDs may be other accounts. Once it is removed, the
    // name can only refer to a different account. Plans are built from the live definitions, not the share
    // list, because another tool may change a share at any time.
    struct ShareUpdate {
        UserShare share;
        QStringList others; // The other entries, in order
        bool deleteShare = false;
        // The user's own entry reads as a name before removal and as a SID
        // after it, so compare everything else
        [[nodiscard]] bool sameChange(const ShareUpdate &other) const
        {
            return share.name == other.share.name && share.path == other.share.path
                   && share.comment == other.share.comment && share.guestOk == other.share.guestOk
                   && others == other.others && deleteShare == other.deleteShare;
        }
    };
    // Identify the account now so the helper removes it only if it is still
    // the same one when the removal runs
    QMap<QString, QString> sambaUsers;
    const QString expectedSid = selectedItems.first()->data(Qt::UserRole).toString();
    if (!expectedSid.startsWith("S-1-") || !readSambaUsers(&sambaUsers)) {
        QMessageBox::critical(this, tr("Error"), tr("Could not read the Samba account for %1.").arg(user));
        refreshUserList();
        return;
    }

    if (sambaUsers.value(user) != expectedSid) {
        selectedAccountChanged(user);
        return;
    }

    const QString localNetbiosName = netbiosName();
    bool accountRemoved = false;
    const auto planUpdates = [this, &user, &expectedSid, &accountRemoved, &localNetbiosName](QList<ShareUpdate> *updates, QString *error) {
        QList<UserShare> shares;
        if (!readUserShares(&shares, error)) {
            return false;
        }
        updates->clear();
        for (const UserShare &share : std::as_const(shares)) {
            QStringList others;
            bool listed = false;
            for (const QString &entry : share.acl.split(',', Qt::SkipEmptyParts)) {
                const QString principal = entry.section(':', 0, 0);
                bool isUser = principal.compare(expectedSid, Qt::CaseInsensitive) == 0;
                if (!isUser && !accountRemoved) {
                    const QString qualifier = principal.contains('\\') ? principal.section('\\', 0, -2) : QString();
                    isUser = principal.section('\\', -1).compare(user, Qt::CaseInsensitive) == 0
                             && (qualifier.isEmpty() || qualifier.compare(localNetbiosName, Qt::CaseInsensitive) == 0);
                }
                if (isUser) {
                    listed = true;
                } else {
                    // net usershare add rejects some uppercase letters that info prints
                    others << principal + ':' + entry.section(':', 1).toLower();
                }
            }
            if (listed) {
                // A share left with only Deny entries is as unreachable as one left
                // with none, and an empty ACL would make net usershare add default
                // to Everyone:R, so offer to remove both instead
                const bool grantsAccess = std::any_of(others.cbegin(), others.cend(),
                                                      [](const QString &entry) { return !entry.endsWith(":d"); });
                updates->append({share, others, !grantsAccess});
            }
        }
        return true;
    };

    enum class Choice { Cancel, Update, Keep };
    const auto confirmUpdates = [this, &user](const QList<ShareUpdate> &updates, bool changed) {
        QStringList updatedNames;
        QStringList removedNames;
        for (const ShareUpdate &update : updates) {
            (update.deleteShare ? removedNames : updatedNames) << update.share.name;
        }
        QString text = changed ? tr("%1 was removed, but the shares changed in the meantime. "
                                    "%1 is now listed on these shares:").arg(user)
                               : tr("%1 is listed on these shares:").arg(user);
        if (!updatedNames.isEmpty()) {
            text += "\n\n" + tr("Remove %1's access from: %2").arg(user, updatedNames.join(", "));
        }
        if (!removedNames.isEmpty()) {
            text += "\n\n" + tr("Remove these shares, which no one else can access: %1").arg(removedNames.join(", "));
        }
        QMessageBox box(QMessageBox::Question, tr("Remove User"), text, QMessageBox::NoButton, this);
        auto *removeButton = box.addButton(tr("Remove from Shares"), QMessageBox::AcceptRole);
        auto *keepButton = box.addButton(tr("Keep Entries"), QMessageBox::ActionRole);
        if (!changed) {
            box.addButton(QMessageBox::Cancel);
        }
        box.setDefaultButton(removeButton);
        box.exec();
        return box.clickedButton() == removeButton ? Choice::Update
             : box.clickedButton() == keepButton   ? Choice::Keep
                                                   : Choice::Cancel;
    };

    QList<ShareUpdate> confirmed;
    QString error;
    bool updateShares = false;
    if (!planUpdates(&confirmed, &error)) {
        QMessageBox box(QMessageBox::Warning, tr("Remove User"),
                        tr("Could not check which shares list %1. Remove the user without changing any shares?")
                            .arg(user),
                        QMessageBox::Yes | QMessageBox::Cancel, this);
        box.setDetailedText("net usershare info\n\n" + error);
        box.setDefaultButton(QMessageBox::Cancel);
        if (box.exec() != QMessageBox::Yes) {
            return;
        }
    } else if (confirmed.isEmpty()) {
        // Nothing lists the user yet, but a share may start to before the
        // account is removed, so check again afterwards
        updateShares = true;
    } else {
        const Choice choice = confirmUpdates(confirmed, false);
        if (choice == Choice::Cancel) {
            return;
        }
        updateShares = choice == Choice::Update;
    }

    const int result = runSambaHelper({"removesambauser", user, expectedSid});
    if (result == 4) {
        selectedAccountChanged(user);
        return;
    }
    if (result != 0) {
        const QString details = QString::fromLocal8Bit(proc.readAllStandardError()).trimmed();
        QMessageBox::critical(this, tr("Error"),
                              tr("Cannot delete user: ") + user + (details.isEmpty() ? QString() : "\n\n" + details));
        refreshUserList();
        return;
    }
    accountRemoved = true;

    // Change one share at a time, reading the shares again just before each
    // change, and ask again about anything that no longer matches what was
    // confirmed
    QStringList handled;
    QStringList failed;
    while (updateShares) {
        QList<ShareUpdate> current;
        if (!planUpdates(&current, &error)) {
            QMessageBox::critical(this, tr("Error"),
                                  tr("%1 was removed, but the shares could not be checked, so the remaining shares "
                                     "were not changed. Error message:\n\n%2")
                                      .arg(user, error));
            break;
        }
        current.removeIf([&handled](const ShareUpdate &update) { return handled.contains(update.share.name); });
        if (current.isEmpty()) {
            break;
        }
        const auto next = std::find_if(current.cbegin(), current.cend(), [&confirmed](const ShareUpdate &update) {
            return std::any_of(confirmed.cbegin(), confirmed.cend(),
                               [&update](const ShareUpdate &approved) { return approved.sameChange(update); });
        });
        if (next == current.cend()) {
            if (confirmUpdates(current, true) != Choice::Update) {
                break;
            }
            confirmed = current;
            continue;
        }

        const UserShare &share = next->share;
        handled << share.name;
        const int result = next->deleteShare
            ? run("net", {"usershare", "delete", share.name})
            : run("net", {"usershare", "add", share.name, share.path, share.comment, next->others.join(','),
                          share.guestOk == "y" ? "guest_ok=y" : "guest_ok=n"});
        if (result != 0) {
            failed << share.name;
        }
    }
    if (!failed.isEmpty()) {
        QMessageBox::critical(this, tr("Error"),
                              tr("%1 was removed, but these shares could not be updated: %2").arg(user, failed.join(", ")));
    }
    refreshShareList();
    refreshUserList();
}

bool MainWindow::validatePassword(const QString &password, const QString &confirmation)
{
    if (password.isEmpty() || confirmation.isEmpty()) {
        QMessageBox::critical(this, tr("Error"), tr("Password fields cannot be empty."));
        return false;
    }
    if (password != confirmation) {
        QMessageBox::critical(this, tr("Error"), tr("Passwords don't match, please enter again."));
        return false;
    }
    if (password.contains(u'\n') || password.contains(u'\r') || password.contains(QChar::Null)) {
        QMessageBox::critical(this, tr("Error"), tr("Passwords cannot contain line breaks or null characters."));
        return false;
    }
    return true;
}

void MainWindow::pushAddUser_clicked()
{
    QDialog dialog(this);
    QFormLayout form(&dialog);
    form.addRow(new QLabel(tr("Enter the username and password:")));

    auto *username = new QLineEdit(&dialog);
    auto *password = new QLineEdit(&dialog);
    auto *password2 = new QLineEdit(&dialog);
    password->setEchoMode(QLineEdit::Password);
    password2->setEchoMode(QLineEdit::Password);
    form.addRow(tr("Username:"), username);
    form.addRow(tr("Password:"), password);
    form.addRow(tr("Confirm password:"), password2);

    QDialogButtonBox buttonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Horizontal, &dialog);
    form.addRow(&buttonBox);

    connect(&buttonBox, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttonBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() == QDialog::Accepted) {
        const QString userText = username->text();
        const QString passText = password->text();
        const QString passText2 = password2->text();

        if (userText.isEmpty()) {
            QMessageBox::critical(this, tr("Error"), tr("Empty username, please enter a name."));
            return;
        }
        // getent also matches numeric UIDs; accept only a name match and use the
        // canonical spelling NSS reports
        const QString accountName = run("getent", {"passwd", "--", userText}) == 0
            ? QString::fromLocal8Bit(proc.readAllStandardOutput()).section(':', 0, 0)
            : QString();
        if (accountName.compare(userText, Qt::CaseInsensitive) != 0) {
            QMessageBox::critical(this, tr("Error"),
                                  tr("Matching linux user not found on system, "
                                     "make sure you enter a valid username."));
            return;
        }
        if (!validatePassword(passText, passText2)) {
            return;
        }
        // Adding an existing account would reset its password. The helper
        // refuses that too; checking here first avoids an authentication prompt.
        const QString existsMessage
            = tr("A Samba account for %1 already exists. To change its password, select it and click Password.")
                  .arg(accountName);
        QMap<QString, QString> sambaUsers;
        if (readSambaUsers(&sambaUsers)) {
            const QStringList names = sambaUsers.keys();
            if (names.contains(accountName, Qt::CaseInsensitive)) {
                QMessageBox::warning(this, tr("Warning"), existsMessage);
                refreshUserList();
                return;
            }
        }
        QStringList args {"addsambauser", accountName};
        QByteArray passwordInput = passText.toUtf8();
        passwordInput.append('\n');
        const int result = runSambaHelper(args, passwordInput);
        if (result == 3) {
            QMessageBox::warning(this, tr("Warning"), existsMessage);
        } else if (result != 0) {
            const QString details = QString::fromLocal8Bit(proc.readAllStandardError()).trimmed();
            QMessageBox::critical(this, tr("Error"),
                                  tr("Could not add user.") + (details.isEmpty() ? QString() : "\n\n" + details));
            return;
        }
    }
    refreshUserList();
}

void MainWindow::pushUserPassword_clicked()
{
    const auto selectedItems = ui->listWidgetUsers->selectedItems();
    if (selectedItems.isEmpty()) {
        QMessageBox::warning(this, tr("Warning"), tr("No user selected."));
        return;
    }

    const QString currentUser = selectedItems.first()->text();
    const QString expectedSid = selectedItems.first()->data(Qt::UserRole).toString();
    QDialog dialog(this);
    QFormLayout form(&dialog);
    form.addRow(new QLabel(tr("Change the password for '%1'").arg(currentUser)));

    auto *password = new QLineEdit(&dialog);
    auto *passwordConfirm = new QLineEdit(&dialog);
    password->setEchoMode(QLineEdit::Password);
    passwordConfirm->setEchoMode(QLineEdit::Password);
    form.addRow(tr("Password:"), password);
    form.addRow(tr("Confirm password:"), passwordConfirm);

    QDialogButtonBox buttonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Horizontal, &dialog);
    form.addRow(&buttonBox);

    connect(&buttonBox, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttonBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() == QDialog::Accepted) {
        const QString passwordText = password->text();
        const QString passwordConfirmText = passwordConfirm->text();

        if (!validatePassword(passwordText, passwordConfirmText)) {
            return;
        }

        QStringList args {"changesambapasswd", currentUser, expectedSid};
        QByteArray passwordInput = passwordText.toUtf8();
        passwordInput.append('\n');
        const int result = runSambaHelper(args, passwordInput);
        if (result == 4) {
            selectedAccountChanged(currentUser);
            return;
        }
        if (result != 0) {
            QMessageBox::critical(this, tr("Error"), tr("Could not change password."));
            return;
        }
        QMessageBox::information(this, tr("Success"), tr("Password changed successfully for '%1'.").arg(currentUser));
    }
}

void MainWindow::pushRemoveShare_clicked()
{
    const auto selectedItems = ui->treeWidgetShares->selectedItems();
    if (selectedItems.isEmpty()) {
        QMessageBox::warning(this, tr("Warning"), tr("No share selected."));
        return;
    }

    const UserShare share = displayedShare(selectedItems.first());
    if (share.name.isEmpty()) {
        QMessageBox::warning(this, tr("Warning"), tr("Selected share is empty."));
        return;
    }

    if (!shareStillMatches(share)) {
        return;
    }
    if (run("net", {"usershare", "delete", share.name}) != 0) {
        QMessageBox::critical(this, tr("Error"), tr("Cannot delete share: ") + share.name);
        return;
    }

    refreshShareList();
    QMessageBox::information(this, tr("Success"), tr("Share deleted successfully: ") + share.name);
}

void MainWindow::pushEditShare_clicked()
{
    if (commandRunning) {
        return;
    }
    const auto selectedItems = ui->treeWidgetShares->selectedItems();
    if (selectedItems.isEmpty()) {
        QMessageBox::warning(this, tr("Warning"), tr("No share selected."));
        return;
    }

    if (run("pgrep", {"smbd"}) != 0) {
        QMessageBox::critical(this, tr("Error"),
                              tr("Samba service is not running. Please start Samba before adding or editing shares"));
        return;
    }

    EditShare editshare(this);
    editshare.setWindowTitle(tr("Edit Share"));
    buildUserList(&editshare);

    const UserShare original = displayedShare(selectedItems.first());
    editshare.ui->textShareName->setText(original.name);
    editshare.ui->textShareName->setReadOnly(true);
    editshare.ui->textShareName->setToolTip(tr("Share names cannot be changed when editing an existing share."));
    editshare.ui->labelEditNote->show();
    editshare.ui->textSharePath->setText(original.path);
    editshare.ui->textComment->setText(original.comment);
    editshare.ui->comboGuestOK->setCurrentIndex(original.guestOk == "y" ? 0 : 1);

    QStringList permissionList = original.acl.split(',', Qt::SkipEmptyParts);

    const QString localNetbiosName = netbiosName();

    // Only reuse a bare-name control for an unknown qualifier when no other
    // principal in the ACL claims that name. Keep the original principal on save.
    QMap<QString, QStringList> principalsByName;
    for (const QString &item : permissionList) {
        const QString principal = item.section(':', 0, 0);
        const QString name = principal.section('\\', -1);
        if (!principalsByName[name].contains(principal)) {
            principalsByName[name] << principal;
        }
    }

    for (const QString &item : permissionList) {
        const QStringList parts = item.split(':');
        if (parts.size() != 2) {
            QMessageBox::critical(this, tr("Error"), tr("Error processing permissions: ") + item);
            return;
        }

        const QString principal = parts.at(0);
        const qsizetype separator = principal.lastIndexOf('\\');
        const QString qualifier = separator < 0 ? QString() : principal.left(separator);
        const QString user = separator < 0 ? principal : principal.mid(separator + 1);
        const QString permission = parts.at(1).toLower();
        if (permission != "d" && permission != "r" && permission != "f") {
            QMessageBox::critical(this, tr("Error"), tr("Error processing permissions: ") + item);
            return;
        }

        const bool knownLocal = qualifier.isEmpty() || qualifier.compare(localNetbiosName, Qt::CaseInsensitive) == 0;
        auto *groupBox = editshare.ui->frameUsers->findChild<QGroupBox *>(user, Qt::FindDirectChildrenOnly);
        if (!groupBox || (!knownLocal && principalsByName.value(user).size() != 1)) {
            groupBox = editshare.ui->frameUsers->findChild<QGroupBox *>(principal, Qt::FindDirectChildrenOnly);
            if (!groupBox) {
                groupBox = editshare.addUser(principal);
            }
        }

        const QString controlName = groupBox->objectName();
        // Each control holds a single permission, so several rules for one
        // account cannot be represented without dropping or reordering them.
        if (editshare.permissionOrder.contains(controlName)) {
            QMessageBox::critical(this, tr("Error"),
                                  tr("This share has more than one permission rule for %1 and cannot be edited "
                                     "here without changing its access. Use 'net usershare' to edit it.")
                                      .arg(groupBox->property("principal").toString()));
            return;
        }
        editshare.permissionOrder << controlName;
        groupBox->setProperty("principal", principal);
        groupBox->setProperty("originalPermission", permission);
        editshare.addRemoveButton(groupBox);
        if (!knownLocal) {
            groupBox->setTitle(principal);
        }
        const QString controlPrefix = permission == "d" ? "*Deny*" : permission == "r" ? "*ReadOnly*" : "*FullAccess*";
        groupBox->findChild<QRadioButton *>(controlPrefix + controlName)->setChecked(true);
    }

    // Do not offer an unused bare-name rule alongside several qualified entries
    // whose relationship to the local account cannot be established.
    for (auto it = principalsByName.cbegin(); it != principalsByName.cend(); ++it) {
        auto *groupBox = editshare.ui->frameUsers->findChild<QGroupBox *>(it.key(), Qt::FindDirectChildrenOnly);
        if (groupBox && !editshare.permissionOrder.contains(it.key()) && it.value().size() > 1) {
            groupBox->setEnabled(false);
            groupBox->setToolTip(tr("Several existing rules refer to this name; edit them individually."));
        }
    }

    addEditShares(&editshare, &original);
}

void MainWindow::pushAddShare_clicked()
{
    if (run("pgrep", {"smbd"}) != 0) {
        QMessageBox::critical(this, tr("Error"),
                              tr("Samba service is not running. Please start Samba before adding or editing shares"));
        return;
    }

    if (ui->listWidgetUsers->count() == 0
#ifdef APPIMAGE_BUILD
        && !administrativeImage.isEmpty()
#endif
    ) {
        QMessageBox::critical(this, tr("Error"), tr("Please add a Samba user before creating a share."));
        return;
    }

    EditShare editshare(this);
    editshare.setWindowTitle(tr("Add Share"));
    buildUserList(&editshare);
    addEditShares(&editshare);
}
