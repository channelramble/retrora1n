// skeuse_passcode.h : is a passcode set, also if the Secure Enclave doesn't answer for once? SpringBoard asks this before it locks, when
// it starts and before it checks a code. "No" opens the phone, so it has to be known and not guessed: a file keeps it for the next start.
// Any app can delete that one, so there's another one of root's, see ../passcode/skeuse_keybag.c.
// No Apple code in here, so that it can be tested on a Mac.
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

// state: 3 is a phone without a passcode, below 0 is no answer
static int passcode_is_set(int state, const char *file, const char *roots) {
    static int known = -1;
    int set = state != 3;
    if (state < 0)
        return known < 0 ? !access(file, F_OK) || !access(roots, F_OK) : known;
    if (set == known)
        return set;
    if (!set)
        unlink(file);
    int fd = set ? open(file, O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK, 0644) : -1;
    if (fd >= 0)
        close(fd);
    return known = set;
}

// Settings that bring SpringBoard up without the lock screen, or keep it from locking. The first two are for a change of the language,
// the others are Apple's own, for its programmers. Every program on the phone can write them, and into more than one file.
static int skips_the_lock(const char *setting) {
    static const char *const all[] = {"SBLanguageRestart", "SBLanguageRestartForSetup", "SBDontLockAfterCrash", "SBDontLockEver", "SBDontDimOrLockOnAC"};
    for (unsigned i = 0; i < sizeof all / sizeof *all; i++)
        if (!strcmp(setting, all[i]))
            return 1;
    return 0;
}
