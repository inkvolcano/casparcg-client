// Embedded transforms stay inside their item: when each command of an item goes to
// the server, on a counted clock. What the server draws was recorded frame by frame
// on 2.4.3 and 2.5.0: the picture on air used to jump into the next item's
// transforms, and the item after that kept them.

#include "../src/Caspar/LayerTakes.h"
#include "../src/Osc/LoadedBehind.h"

#include <QtCore/QTextStream>

static int checks = 0;
static int failures = 0;

static void expect(const QStringList& actual, const QStringList& expected, const QString& what)
{
    checks++;
    if (actual == expected)
        return;

    failures++;
    QTextStream(stdout) << "  FAIL  " << what << "\n        got      " << actual.join(" | ")
                        << "\n        expected " << expected.join(" | ") << "\n";
}

static void expectDue(const std::optional<qint64>& actual, qint64 expected, const QString& what)
{
    // -1: nothing is due.
    checks++;
    if (actual.value_or(-1) == expected)
        return;

    failures++;
    QTextStream(stdout) << "  FAIL  " << what << "\n        got      " << actual.value_or(-1)
                        << "\n        expected " << expected << "\n";
}

static const QString CLEAR = "MIXER 1-10 CLEAR";
static const QString GO = "PLAY 1-10";
static const QStringList DIM = { "MIXER 1-10 OPACITY 0.5 DEFER", "MIXER 1 COMMIT" };

static QStringList clip(const QString& name)
{
    return { QString("PLAY 1-10 \"%1\" CUT 1 Linear RIGHT").arg(name) };
}

static QStringList loaded(const QString& name, const QString& last = "")
{
    return { QString("LOADBG 1-10 \"%1\" CUT 1 Linear RIGHT%2").arg(name).arg(last) };
}

int main(int argc, char* argv[])
{
    Q_UNUSED(argc);
    Q_UNUSED(argv);

    QTextStream(stdout) << "Layer takes\n";

    {
        LayerTakes takes;
        expect(takes.play(1, 10, clip("A"), 0), QStringList(CLEAR) + clip("A"), "an item starts on a clean layer");
        expect(takes.play(1, 10, clip("B"), 1000), QStringList(CLEAR) + clip("B"), "the same settings: no wait");

        expect(takes.play(1, 10, DIM + clip("C"), 2000), loaded("C"), "other settings: loaded behind the picture first");
        expectDue(takes.nextDeadline(), 2100, "and taken 100 ms later");
        expect(takes.poll(2099), {}, "not before");
        expect(takes.poll(2100), DIM + QStringList(GO), "together with its settings");

        expect(takes.play(1, 10, clip("D"), 3000), loaded("D"), "the way back is the same");
        expect(takes.poll(3100), { CLEAR, GO }, "nothing of the item before is left");
    }
    {
        LayerTakes takes;
        takes.play(1, 10, clip("A"), 0);
        takes.clip(1, 10, 4000, false, 200);
        expect(takes.play(1, 10, DIM + loaded("B", " AUTO"), 300), loaded("B", " AUTO"), "an AUTO item loads at once");
        expectDue(takes.nextDeadline(), 4140, "its settings wait for the end of the clip in front");
        takes.pass("PAUSE 1-10");
        expectDue(takes.nextDeadline(), -1, "a paused clip has no end");
        takes.clip(1, 10, 3000, false, 3000);
        expectDue(takes.nextDeadline(), 5940, "it goes on");
        expect(takes.poll(5940), DIM + QStringList(GO), "the settings go with the clip");
    }
    {
        LayerTakes takes;
        const QString row = "MIXER 1-10 OPACITY 0.3 1 Linear";
        takes.play(1, 10, clip("A"), 0);
        expect(takes.pass(row), { row }, "a mixer row works on what is on air");
        expect(takes.play(1, 10, clip("B"), 1000), loaded("B"), "the next item starts clean");
        expect(takes.pass(row), {}, "a row played just after an item that waits goes with it");
        expect(takes.poll(1100), { CLEAR, GO, row }, "in the order they were played");
        expect(takes.pass("MIXER 1-11 OPACITY 0 1 Linear"), { "MIXER 1-11 OPACITY 0 1 Linear" }, "other layers are left alone");
    }
    {
        LayerTakes takes;
        takes.play(1, 10, clip("A"), 0);
        takes.play(1, 10, DIM + clip("B"), 1000);
        expect(takes.pass("STOP 1-10"), DIM + QStringList({ GO, "STOP 1-10" }), "a stop ends the item that waited too");
        expectDue(takes.nextDeadline(), -1, "nothing comes on after a stop");
    }
    for (const QString& clear : { QString("CLEAR 1-10"), QString("CLEAR 1") })
    {
        LayerTakes takes;
        takes.play(1, 10, clip("A"), 0);
        takes.play(1, 10, DIM + clip("B"), 1000);
        expect(takes.pass(clear), { clear }, "a clear drops the item that waited");
        expectDue(takes.nextDeadline(), -1, "nothing comes on after a clear");
    }

    // The server's reports.
    {
        LayerTakes takes;
        takes.play(1, 10, clip("A"), 0);
        expect(takes.report(1, { { 10, "" } }, 990), {}, "nothing waits");
        takes.play(1, 10, DIM + clip("B"), 1000);
        expect(takes.report(1, { { 10, "" } }, 1010), {}, "the clip is not loaded yet");
        expect(takes.report(1, { { 10, "ffmpeg" } }, 1030), {}, "loaded, but without a picture yet");
        expect(takes.report(1, { { 10, "ffmpeg" } }, 1050), {}, "one frame later");
        expect(takes.poll(1069), {}, "it waits for a report");
        expect(takes.report(1, { { 11, "" } }, 1070), {}, "one about this layer");
        expect(takes.report(1, { { 10, "ffmpeg" } }, 1070), DIM + QStringList(GO), "a clip is taken 40 ms after it was loaded");
        expectDue(takes.nextDeadline(), -1, "once");
    }
    for (const QString& producer : { QString("image"), QString("color") })
    {
        LayerTakes takes;
        takes.play(1, 10, clip("A"), 0);
        takes.play(1, 10, DIM + clip("B"), 1000);
        expect(takes.report(1, { { 10, producer } }, 1015), DIM + QStringList(GO), "a still and a colour are taken as soon as they are loaded");
    }
    {
        LayerTakes takes;
        takes.play(1, 10, clip("A"), 0);
        takes.play(1, 10, DIM + clip("B"), 1000);
        takes.report(1, { { 10, "html" } }, 1015);
        expect(takes.report(1, { { 10, "html" } }, 1114), {}, "a page gets the whole wait");
        expect(takes.report(1, { { 10, "html" } }, 1115), DIM + QStringList(GO), "from when it was loaded");
    }
    {
        LayerTakes takes;
        takes.play(1, 10, clip("A"), 0);
        takes.play(1, 10, DIM + clip("B"), 1000);
        for (qint64 now = 1010; now < 1900; now += 20)
            expect(takes.report(1, { { 10, "" } }, now) + takes.poll(now), {}, "a clip that opens slowly keeps its settings back");
        expect(takes.report(1, { { 10, "ffmpeg" } }, 1910), {}, "until it is loaded");
        expect(takes.report(1, { { 10, "ffmpeg" } }, 1950), DIM + QStringList(GO), "and has a picture");
    }
    {
        LayerTakes takes;
        takes.play(1, 10, clip("A"), 0);
        takes.play(1, 10, DIM + clip("B"), 1000);
        takes.report(1, { { 10, "" } }, 1950);
        expectDue(takes.nextDeadline(), 2000, "a clip that is never loaded waits a second at most");
        takes.play(1, 10, DIM + clip("C"), 3000);
        takes.report(1, { { 10, "" } }, 3020);
        expectDue(takes.nextDeadline(), 3120, "reports that stop are not waited for");
    }
    {
        LayerTakes takes;
        takes.play(1, 10, clip("A"), 0);
        takes.report(1, { { 10, "image" } }, 990);
        takes.play(1, 10, DIM + clip("B"), 1000);
        expect(takes.report(1, { { 10, "image" } }, 1010), {}, "what was loaded behind before is not the new clip");
        expect(takes.report(1, { { 10, "ffmpeg" } }, 1100), DIM + QStringList(GO), "so that waits the whole time");
    }
    {
        LayerTakes takes;
        takes.play(1, 10, clip("A"), 0);
        takes.clip(1, 10, 4000, false, 200);
        takes.play(1, 10, DIM + loaded("B", " AUTO"), 300);
        expect(takes.report(1, { { 10, "ffmpeg" } }, 4139), {}, "an AUTO item waits for the end of the clip in front");
        expectDue(takes.nextDeadline(), 4180, "a report is given 40 ms");
        expect(takes.report(1, { { 10, "ffmpeg" } }, 4150), DIM + QStringList(GO), "it goes with the first report after that");
    }
    {
        LoadedBehind::Channels read;
        LoadedBehind::read("/channel/1/stage/layer/10/background/producer", "empty", read);
        LoadedBehind::read("/channel/1/stage/layer/11/background/producer", "transition", read);
        LoadedBehind::read("/channel/1/stage/layer/11/background/transition/producer", "ffmpeg", read);
        LoadedBehind::read("/channel/2/stage/layer/1/background/producer", "html", read);
        LoadedBehind::read("/channel/2/stage/layer/2/foreground/producer", "html", read);
        LoadedBehind::read("/channel/2/stage/layer/3/background/transition/type", "cut", read);
        LoadedBehind::read("/channel/2/mixer/audio/volume", "0", read);
        checks++;
        const LoadedBehind::Channels expected = { { 1, { { 10, "" }, { 11, "ffmpeg" } } }, { 2, { { 1, "html" } } } };
        if (read != expected)
        {
            failures++;
            QTextStream(stdout) << "  FAIL  what a report says is loaded\n";
        }
    }

    QTextStream(stdout) << "\n" << (checks - failures) << " passed, " << failures << " failed\n";
    return failures == 0 ? 0 : 1;
}
