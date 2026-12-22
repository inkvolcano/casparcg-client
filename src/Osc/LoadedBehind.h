#pragma once

// What a server's OSC report says is loaded behind the picture on each layer.
//
// The server reports once for every frame, just before it draws the next one. See
// LayerTakes.h for what that is used for.
//
// Header-only, so that tools/test-layertakes.cpp can check it on its own.

#include <QtCore/QMap>
#include <QtCore/QString>

#include <cstdio>
#include <cstring>

class LoadedBehind
{
    public:
        // The producer by channel and layer, empty where nothing is loaded.
        using Channels = QMap<int, QMap<int, QString>>;

        // Reads one message; false when it is about something else.
        static bool read(const char* path, const QString& value, Channels& channels)
        {
            int channel = 0;
            int layer = 0;
            int rest = 0;
            if (std::sscanf(path, "/channel/%d/stage/layer/%d/background/%n", &channel, &layer, &rest) != 2 || rest == 0)
                return false;

            // Everything is loaded with a transition around it, whose own content is
            // reported after it.
            const char* what = path + rest;
            if (std::strcmp(what, "producer") == 0)
                channels[channel][layer] = value == "empty" ? QString("") : value;
            else if (std::strcmp(what, "transition/producer") == 0)
                channels[channel][layer] = value;
            else
                return false;
            return true;
        }
};
