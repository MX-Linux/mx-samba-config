/**********************************************************************
 *  mainwindow.h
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
#pragma once

#include <QMap>
#include <QMessageBox>
#include <QProcess>
#include <QSettings>

#include "editshare.h"

class QTreeWidgetItem;

namespace Ui
{
class MainWindow;
}

class MainWindow : public QDialog
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;
    void centerWindow();
    void setConnections();

public slots:

private slots:
    void pushAbout_clicked();
    void pushAddShare_clicked();
    void pushAddUser_clicked();
    void pushEditShare_clicked();
    void pushEnableDisableSamba_clicked();
    void pushHelp_clicked();
    void pushRemoveShare_clicked();
    void pushRemoveUser_clicked();
    void pushStartStopSamba_clicked();
    void pushUserPassword_clicked();

private:
    struct UserShare {
        QString name;
        QString path;
        QString comment;
        QString acl;
        QString guestOk;
        bool operator==(const UserShare &) const = default;
    };

    static UserShare displayedShare(const QTreeWidgetItem *item);
    bool shareStillMatches(const UserShare &expected);
    void addEditShares(EditShare *editshare, const UserShare *original = nullptr);

    Ui::MainWindow *ui;
    QString emptyUserListText;
    QProcess proc;
    bool commandRunning = false;
#ifdef APPIMAGE_BUILD
    QString administrativeImage;
#endif
    QSettings settings;
    const QString smbUnit = sambaUnit(); // systemd unit of the Samba file server
    bool validatePassword(const QString &password, const QString &confirmation);
    void selectedAccountChanged(const QString &user);
    bool readSambaUsers(QMap<QString, QString> *users);
    int runSambaHelper(const QStringList &args = {}, const QByteArray &input = {});
    int run(const QString &, const QStringList &, const QByteArray &input = {});
    void buildUserList(EditShare *);
    QString netbiosName();
    bool readUserShares(QList<UserShare> *shares, QString *error);
    void checkHomesShare();
    void checkSambashareGroup();
    void checksamba();
    static QString sambaUnit();
    void disablesamba();
    void enablesamba();
    bool runServiceAction(const QString &action, const QString &failureMessage);
    void refreshShareList();
    void refreshUserList();
    void startsamba();
    void stopsamba();
};
