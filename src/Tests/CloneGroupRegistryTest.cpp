#include <QtTest>
#include "CloneGroupRegistry.h"
#include "Commands/HttpGetCommand.h"
#include "Commands/PlayoutCommand.h"
#include "Commands/TemplateCommand.h"

class CloneGroupRegistryTest : public QObject
{
    Q_OBJECT

private slots:
    void registerAndSync()
    {
        CloneGroupRegistry registry;
        PlayoutCommand cmd1;
        PlayoutCommand cmd2;

        registry.registerCommand("group1", &cmd1);
        registry.registerCommand("group1", &cmd2);

        cmd1.setChannel(5);
        registry.syncFromSource("group1", &cmd1);

        // cmd2 should now have channel 5 from sync.
        QCOMPARE(cmd2.getChannel(), 5);

        registry.unregisterCommand(&cmd1);
        registry.unregisterCommand(&cmd2);
    }

    void syncDoesNotAffectSource()
    {
        CloneGroupRegistry registry;
        PlayoutCommand cmd1;
        PlayoutCommand cmd2;

        registry.registerCommand("group1", &cmd1);
        registry.registerCommand("group1", &cmd2);

        cmd1.setChannel(3);
        cmd1.setVideolayer(7);
        registry.syncFromSource("group1", &cmd1);

        // Source should be unchanged.
        QCOMPARE(cmd1.getChannel(), 3);
        QCOMPARE(cmd1.getVideolayer(), 7);
        // Sibling should be synced.
        QCOMPARE(cmd2.getChannel(), 3);
        QCOMPARE(cmd2.getVideolayer(), 7);

        registry.unregisterCommand(&cmd1);
        registry.unregisterCommand(&cmd2);
    }

    void emptyGroupIdDoesNothing()
    {
        CloneGroupRegistry registry;
        PlayoutCommand cmd;
        registry.registerCommand("", &cmd);
        // Should not crash, and isSyncing should be false.
        QVERIFY(!registry.isSyncing());
    }

    void isSyncingGuard()
    {
        CloneGroupRegistry registry;
        QVERIFY(!registry.isSyncing());
    }

    void unregisterLastTwoClearsCloneGroupId()
    {
        CloneGroupRegistry registry;
        PlayoutCommand cmd1;
        PlayoutCommand cmd2;

        cmd1.setCloneGroupId("grp");
        cmd2.setCloneGroupId("grp");
        registry.registerCommand("grp", &cmd1);
        registry.registerCommand("grp", &cmd2);

        // Unregister one — group shrinks to 1 member, should auto-dissolve.
        registry.unregisterCommand(&cmd1);

        // The remaining member's cloneGroupId should be cleared.
        QCOMPARE(cmd2.getCloneGroupId(), QString(""));
    }

    void templateSyncReplacesDataRows()
    {
        CloneGroupRegistry registry;
        TemplateCommand cmd1;
        TemplateCommand cmd2;
        registry.registerCommand("grp", &cmd1);
        registry.registerCommand("grp", &cmd2);

        cmd1.setTemplateDataModels({ KeyValueModel("f0", "Hello") });
        cmd2.setTemplateDataModels({ KeyValueModel("f0", "Hello") });

        // Each edit syncs; the sibling used to gain a copy of every row.
        registry.syncFromSource("grp", &cmd1);
        registry.syncFromSource("grp", &cmd1);
        QCOMPARE(cmd2.getTemplateDataModels().size(), 1);
        QCOMPARE(cmd2.getTemplateDataModels().at(0).getValue(), QString("Hello"));

        // A source with no rows leaves the sibling with none.
        cmd1.setTemplateDataModels({});
        registry.syncFromSource("grp", &cmd1);
        QCOMPARE(cmd2.getTemplateDataModels().size(), 0);

        registry.unregisterCommand(&cmd1);
        registry.unregisterCommand(&cmd2);
    }

    void httpSyncReplacesDataRows()
    {
        CloneGroupRegistry registry;
        HttpGetCommand cmd1;
        HttpGetCommand cmd2;
        registry.registerCommand("grp", &cmd1);
        registry.registerCommand("grp", &cmd2);

        cmd1.setHttpDataModels({ KeyValueModel("a", "1"), KeyValueModel("b", "2") });
        registry.syncFromSource("grp", &cmd1);
        registry.syncFromSource("grp", &cmd1);
        QCOMPARE(cmd2.getHttpDataModels().size(), 2);

        registry.unregisterCommand(&cmd1);
        registry.unregisterCommand(&cmd2);
    }

    void deletingLinkedRowWhileAnotherGroupHasOneMember()
    {
        // a and b are linked in "g"; c is alone in "h" (a hand-edited or
        // older rundown). Deleting a dissolves g, and clearing b's id
        // re-enters unregisterCommand, which dissolves h under the outer loop:
        // this used to crash.
        PlayoutCommand* a = new PlayoutCommand();
        PlayoutCommand b;
        PlayoutCommand c;
        a->setCloneGroupId("g");
        b.setCloneGroupId("g");
        c.setCloneGroupId("h");

        delete a;

        QCOMPARE(b.getCloneGroupId(), QString(""));
        QCOMPARE(c.getCloneGroupId(), QString(""));
    }
};

int runCloneGroupRegistryTest(int argc, char* argv[])
{
    CloneGroupRegistryTest t;
    return QTest::qExec(&t, argc, argv);
}

#include "CloneGroupRegistryTest.moc"
