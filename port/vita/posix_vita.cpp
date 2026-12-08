// What the game's POSIX code calls that the Vita's newlib does not have.
#include <ctype.h>
#include <fnmatch.h>
#include <unistd.h>

// Win32 file masks (FindFirstFile, _findfirst): '*' and '?' only, as the game's masks have, case folded with
// FNM_CASEFOLD. No brackets or escapes: a Win32 mask has none.
extern "C" int fnmatch(const char* pattern, const char* name, int flags)
{
    const bool fold = (flags & FNM_CASEFOLD) != 0;
    const char* star = NULL; // the last '*' seen, and where in the name its match ends so far
    const char* starName = NULL;
    while (*name)
    {
        if (*pattern == '*')
        {
            star = ++pattern;
            starName = name;
            continue;
        }
        const bool same = fold ? tolower((unsigned char)*pattern) == tolower((unsigned char)*name) : *pattern == *name;
        if (*pattern && (*pattern == '?' || same))
        {
            pattern++;
            name++;
            continue;
        }
        if (!star)
        {
            return FNM_NOMATCH;
        }
        pattern = star; // the '*' takes one more character
        name = ++starName;
    }
    while (*pattern == '*')
    {
        pattern++;
    }
    return *pattern ? FNM_NOMATCH : 0;
}

// No signal reaches a Vita app from outside, so the network code's timeout after one (net_main.cpp) is never armed.
extern "C" unsigned alarm(unsigned)
{
    return 0;
}
