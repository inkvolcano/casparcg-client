#pragma once

// Keeps an item's embedded transforms inside the item.
//
// The mixer's settings belong to a layer of the server, not to what plays on it.
// Left alone, they stay behind for whatever plays there next, and they change the
// outgoing picture as soon as they are sent, while the new clip still needs a frame
// or two to appear. This sits between the items and one server's connection and
// sees to three things:
//
//  - Every item starts on a clean layer: MIXER c-l CLEAR goes out ahead of its
//    content. That takes away what the item before it left and what mixer rows set:
//    a mixer row works on what is on air when it is played.
//  - When the settings change under a picture that is on air, the new content is
//    loaded behind it first and taken PRELOAD_MS later, together with its settings.
//  - An AutoPlay item waits behind a running clip (LOADBG ... AUTO). Its settings
//    wait with it until the clip runs out.
//
// What it cannot do: during a MIX, PUSH, SLIDE or WIPE the server draws the outgoing
// and the incoming picture as one layer, with one set of settings.
//
// Header-only, and without the connection, so that tools/test-layertakes.cpp can
// check it on its own.

#include <QtCore/QList>
#include <QtCore/QMap>
#include <QtCore/QPair>
#include <QtCore/QRegularExpression>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <algorithm>
#include <optional>

class LayerTakes
{
    public:
        // How long content is loaded behind the picture on air before it is taken. The
        // server needs one or two frames to open a clip or a page, and most of one for a
        // still or a colour, which is enough to tear them from their settings.
        static const qint64 PRELOAD_MS = 100;

        // How long before the end of a clip the item waiting behind it is taken, so that
        // the client is there before the server's own AUTO, which would show the new clip
        // with the old settings. About two frames.
        static const qint64 END_LEAD_MS = 60;

        // A clip whose time has not moved for this long is paused, or it has ended when
        // less than ENDED_MS of it is left.
        static const qint64 STILL_MS = 150;

        // A clip that ended holds its last frame, a frame or two short of its length.
        static const qint64 ENDED_MS = 100;

        // Reports of the same run differ by less than this.
        static const qint64 SAME_RUN_MS = 500;

        // An item is played on the layer. lines is all it sends, in order: its mixer
        // settings, its content and its entrance. Returns what to send now; poll() has
        // the rest.
        QStringList play(int channel, int videolayer, const QStringList& lines, qint64 now)
        {
            int at = 0;
            while (at < lines.count() && lines.at(at).startsWith("MIXER "))
                at++;
            if (at == lines.count())
                return lines;
            const QStringList own = lines.mid(0, at);
            const QString content = lines.at(at);
            const QStringList entrance = lines.mid(at + 1);

            Layer& layer = this->layers[qMakePair(channel, videolayer)];
            layer.held.reset();

            const bool block = std::any_of(own.begin(), own.end(),
                                           [](const QString& line) { return line.endsWith(" DEFER"); });

            // A block sets every property it knows. Only mixer rows can have set others
            // (the chroma key), and they are gone with CLEAR.
            QStringList before;
            if (!block || !layer.settings.has_value())
                before.append(QString("MIXER %1-%2 CLEAR").arg(channel).arg(videolayer));
            before.append(own);

            // An entrance leaves its property at its end value.
            const bool changes = !entrance.isEmpty() || !layer.settings.has_value() || layer.settings.value() != own;
            const QString play = QString("PLAY %1-%2").arg(channel).arg(videolayer);

            Held held;
            held.lines = before + QStringList(play) + entrance;
            held.settings = own + entrance;

            if (content.trimmed().endsWith(" AUTO"))
            {
                const bool waits = layer.clip.has_value() &&
                                   (!layer.clip->endsAt.has_value() || layer.clip->endsAt.value() > now);
                if (waits && layer.onAir)
                {
                    if (changes)
                    {
                        held.behindClip = true;
                        if (layer.clip->endsAt.has_value())
                            held.due = layer.clip->endsAt.value() - END_LEAD_MS;
                        layer.held = held;
                    }
                    return QStringList(content);
                }
            }
            else if (changes && layer.onAir && content.startsWith(play + " "))
            {
                held.due = now + PRELOAD_MS;
                layer.held = held;
                return QStringList("LOADBG" + content.mid(4));
            }

            layer.settings = own + entrance;
            layer.onAir = true;
            layer.clip.reset();
            return before + lines.mid(at);
        }

        // Any other command for the server: returns what to send now, which is the command
        // itself with what has to go ahead of it, or nothing when it waits for the item it
        // belongs to.
        QStringList pass(const QString& line)
        {
            const QStringList words = line.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
            const QString verb = words.value(0).toUpper();
            const QStringList address = words.value(1).split('-');
            const QString what = words.value(2).toUpper();
            bool hasChannel = false;
            bool onLayer = false;
            const int channel = address.value(0).toInt(&hasChannel);
            const int videolayer = address.value(1).toInt(&onLayer);
            if (!hasChannel)
                return QStringList(line);

            QStringList out;
            for (auto it = this->layers.begin(); it != this->layers.end(); ++it)
            {
                if (it.key().first != channel || (onLayer && it.key().second != videolayer))
                    continue;

                Layer& layer = it.value();
                if (verb == "MIXER" && what != "COMMIT" && what != "MASTERVOLUME")
                {
                    // A mixer row played with the item, just after it.
                    if (layer.held.has_value() && !layer.held->behindClip && onLayer)
                    {
                        layer.held->lines.append(line);
                        layer.held->settings.reset();
                        return out;
                    }
                    layer.settings.reset();
                }
                else if (verb == "MIXER" && what == "COMMIT")
                {
                    // The rows that wait may be deferred.
                    if (layer.held.has_value() && !layer.held->settings.has_value())
                        layer.held->lines.append(line);
                }
                else if (verb == "CLEAR")
                {
                    layer.held.reset();
                    layer.onAir = false;
                    layer.clip.reset();
                }
                else if (onLayer && (verb == "STOP" || verb == "PLAY" || verb == "LOAD" || verb == "LOADBG"))
                {
                    // What waited comes first: a STOP brings on the item that is loaded with
                    // AUTO, and a load replaces it.
                    if (layer.held.has_value() && !(layer.held->behindClip && verb.startsWith("LOAD")))
                    {
                        layer.settings = layer.held->settings;
                        out.append(layer.held->lines);
                    }
                    layer.held.reset();
                    if (verb != "LOADBG")
                    {
                        layer.onAir = verb != "STOP";
                        layer.clip.reset();
                    }
                }
                else if (onLayer && verb == "PAUSE")
                {
                    if (layer.clip.has_value())
                        layer.clip->endsAt.reset();
                    if (layer.held.has_value() && layer.held->behindClip)
                        layer.held->due.reset();
                }
            }
            out.append(line);
            return out;
        }

        // The server says how much of the clip on a layer is left; looping when it starts
        // again at its end.
        void clip(int channel, int videolayer, qint64 remaining, bool looping, qint64 now)
        {
            const auto it = this->layers.find(qMakePair(channel, videolayer));
            if (it == this->layers.end())
                return;

            Layer& layer = it.value();
            const std::optional<Clip> last = layer.clip;
            const bool moved = !last.has_value() || last->remaining != remaining;

            Clip clip;
            clip.remaining = remaining;
            clip.movedAt = moved ? now : last->movedAt;
            const bool stands = now - clip.movedAt >= STILL_MS;
            if (!looping && !(stands && remaining > ENDED_MS))
            {
                if (moved)
                {
                    // Reports come late, never early: the earliest end is the truest.
                    const qint64 at = now + remaining;
                    const bool same = last.has_value() && last->endsAt.has_value() && qAbs(last->endsAt.value() - at) < SAME_RUN_MS;
                    clip.endsAt = same ? qMin(last->endsAt.value(), at) : at;
                }
                else
                    clip.endsAt = last->endsAt.value_or(now);
            }
            layer.clip = clip;

            if (layer.held.has_value() && layer.held->behindClip)
            {
                layer.held->due.reset();
                if (clip.endsAt.has_value())
                    layer.held->due = clip.endsAt.value() - END_LEAD_MS;
            }
        }

        // When poll() has something to send.
        std::optional<qint64> nextDeadline() const
        {
            std::optional<qint64> next;
            for (const Layer& layer : this->layers)
            {
                if (layer.held.has_value() && layer.held->due.has_value() && (!next.has_value() || layer.held->due.value() < next.value()))
                    next = layer.held->due;
            }
            return next;
        }

        // What is due by now, layer by layer.
        QStringList poll(qint64 now)
        {
            QStringList out;
            for (Layer& layer : this->layers)
            {
                if (!layer.held.has_value() || !layer.held->due.has_value() || layer.held->due.value() > now)
                    continue;
                out.append(layer.held->lines);
                layer.settings = layer.held->settings;
                layer.onAir = true;
                layer.clip.reset();
                layer.held.reset();
            }
            return out;
        }

    private:
        // When the clip on a layer runs out, as far as the server's reports tell.
        struct Clip
        {
            // Not set while it loops or is paused.
            std::optional<qint64> endsAt;
            qint64 remaining = 0;
            qint64 movedAt = 0;
        };

        // Commands that wait for their moment.
        struct Held
        {
            QStringList lines;
            // The mixer settings the layer has once they are sent, not set when a mixer
            // row's are among them.
            std::optional<QStringList> settings;
            // Not set until it is known when the clip in front ends.
            std::optional<qint64> due;
            // Waits for the end of the clip in front.
            bool behindClip = false;
        };

        struct Layer
        {
            // The mixer settings the last item set, not set when something else has changed
            // them since (or nothing is known).
            std::optional<QStringList> settings;
            // Whether an item is on air.
            bool onAir = false;
            std::optional<Clip> clip;
            std::optional<Held> held;
        };

        QMap<QPair<int, int>, Layer> layers;
};
