#pragma once

// The server's names for the easing curves. Header-only so tools/test-ndiinput.cpp
// can check it without the Core library.
//
// The client's lists hold five names the server does not know: it has the
// exponential curves as Expo (an embedded transform's entrance calls them
// Exponential), and it spells EaseOutInBack as EaseOutIntBack
// (common/tweener.cpp, server 2.3 to 2.5). It answers a name it does not know
// with 403: a MIXER value then does not change, and a PLAY or LOADBG puts
// nothing on the layer. The lists, the rundown files and the settings keep the
// client's names; a command translates on its way out.

#include <QtCore/QString>

namespace TweenNames
{
    inline QString serverName(const QString& tween)
    {
        if (tween == "EaseInExponential")
            return "EaseInExpo";
        if (tween == "EaseOutExponential")
            return "EaseOutExpo";
        if (tween == "EaseInOutExponential")
            return "EaseInOutExpo";
        if (tween == "EaseOutInExponential")
            return "EaseOutInExpo";
        if (tween == "EaseOutInBack")
            return "EaseOutIntBack";
        return tween;
    }
}
