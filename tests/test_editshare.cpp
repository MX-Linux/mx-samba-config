#include <QGroupBox>
#include <QPushButton>
#include <QRadioButton>
#include <QTest>

#include "editshare.h"

class TestEditShare : public QObject
{
    Q_OBJECT

private slots:
    void changedDenialsPrecedeExistingRulesAndNewGrants()
    {
        EditShare editor;
        auto *alice = editor.addUser("alice");
        auto *bob = editor.addUser("bob");
        auto *carol = editor.addUser("carol");
        auto *everyone = editor.addUser("Everyone");
        editor.permissionOrder = {"Everyone", "alice", "carol"};
        everyone->setProperty("originalPermission", "f");
        alice->setProperty("originalPermission", "r");
        alice->setProperty("principal", "OFFICE\\alice");
        carol->setProperty("originalPermission", "d");

        auto *allAccess = everyone->findChild<QRadioButton *>("*FullAccess*Everyone");
        auto *readAlice = alice->findChild<QRadioButton *>("*ReadOnly*alice");
        auto *denyAlice = alice->findChild<QRadioButton *>("*Deny*alice");
        auto *readBob = bob->findChild<QRadioButton *>("*ReadOnly*bob");
        auto *denyCarol = carol->findChild<QRadioButton *>("*Deny*carol");
        QVERIFY(allAccess && readAlice && denyAlice && readBob && denyCarol);
        allAccess->click();
        readAlice->click();
        denyCarol->click();
        readBob->click();
        QCOMPARE(editor.permissions(), QStringList({"Everyone:f", "OFFICE\\alice:r", "carol:d", "bob:r"}));

        denyAlice->click();
        QCOMPARE(editor.permissions(), QStringList({"OFFICE\\alice:d", "Everyone:f", "carol:d", "bob:r"}));
    }

    void removeClearsOnlyTheSelectedRule()
    {
        EditShare editor;
        auto *alice = editor.addUser("alice");
        auto *bob = editor.addUser("bob");
        editor.addRemoveButton(alice);
        auto *remove = alice->findChild<QPushButton *>();
        auto *full = alice->findChild<QRadioButton *>("*FullAccess*alice");
        auto *read = bob->findChild<QRadioButton *>("*ReadOnly*bob");
        QVERIFY(remove && full && read);
        full->click();
        read->click();
        QCOMPARE(editor.permissions(), QStringList({"alice:f", "bob:r"}));
        remove->click();
        QCOMPARE(editor.permissions(), QStringList({"bob:r"}));
        full->click();
        QCOMPARE(editor.permissions(), QStringList({"alice:f", "bob:r"}));
    }
};

QTEST_MAIN(TestEditShare)
#include "test_editshare.moc"
