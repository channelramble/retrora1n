// Runs skeuse_passcode.h on a Mac. Every start of SpringBoard is a program of its own.
// xcrun clang tools/compat/test_passcode.c -o /tmp/test_passcode && /tmp/test_passcode
#include "skeuse_passcode.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>

enum { OPEN, LOCKED, LOCKING, NONE, SILENT = -1 };
static char file[] = "/tmp/passcode.XXXXXX", roots[] = "/tmp/passcode.XXXXXX";
static int faults;

// "states" are the answers of the Secure Enclave after one start, "expected" is what SpringBoard is told
static void start(int line, int count, const int *states, const int *expected) {
    int status = 0;
    pid_t child = fork();
    if (!child) {
        alarm(5);
        for (int i = 0; i < count; i++)
            if (passcode_is_set(states[i], file, roots) != expected[i])
                _exit(i + 1);
        _exit(0);
    }
    waitpid(child, &status, 0);
    if (status) {
        faults++;
        printf(WIFEXITED(status) ? "line %d: answer %d is wrong\n" : "line %d: no answer\n", line, WEXITSTATUS(status));
    }
}
#define START(states, expected) start(__LINE__, sizeof(int[])states / sizeof(int), (int[])states, (int[])expected)
#define P(...) {__VA_ARGS__}

int main(void) {
    close(mkstemp(file));
    unlink(file);
    close(mkstemp(roots));
    unlink(roots);
    START(P(SILENT, SILENT), P(0, 0));                          // a new phone
    START(P(NONE, SILENT, NONE), P(0, 0, 0));
    START(P(SILENT), P(0));
    START(P(NONE, OPEN, SILENT, LOCKING, LOCKED), P(0, 1, 1, 1, 1)); // the owner sets one
    START(P(SILENT, SILENT, LOCKED), P(1, 1, 1));
    START(P(LOCKED, SILENT), P(1, 1));
    START(P(SILENT, OPEN, NONE, SILENT), P(1, 1, 0, 0));        // and switches it off again
    START(P(SILENT), P(0));
    START(P(OPEN), P(1));
    START(P(NONE), P(0));                                       // another program switched it off
    START(P(SILENT), P(0));
    if (!access(file, F_OK))
        faults++;
    close(open(roots, O_WRONLY | O_CREAT, 0644));               // an app has deleted the file, but root knows it, too
    START(P(SILENT, SILENT, LOCKED, SILENT), P(1, 1, 1, 1));
    unlink(file);
    START(P(SILENT, NONE, SILENT), P(1, 0, 0));                 // root's is removed a little later
    START(P(NONE, SILENT), P(0, 0));
    if (access(roots, F_OK))                                    // and only by root
        faults++;
    unlink(roots);
    START(P(SILENT), P(0));
    mkfifo(file, 0644);                                         // an app puts something else there: nobody waits, no other file changes
    START(P(LOCKED, SILENT), P(1, 1));
    unlink(file);
    symlink(roots, file);
    START(P(LOCKED), P(1));
    if (!access(roots, F_OK))
        faults++;
    unlink(file);

    const char *const skip[] = {"SBLanguageRestart", "SBLanguageRestartForSetup", "SBDontLockAfterCrash", "SBDontLockEver", "SBDontDimOrLockOnAC"};
    const char *const others[] = {"", "SB", "SBLanguageRestartWhileLocked", "SBDontLock", "SBDontLockEverything", "sbdontlockever", "SBShowRSSI"};
    for (unsigned i = 0; i < sizeof skip / sizeof *skip; i++)
        faults += !skips_the_lock(skip[i]);
    for (unsigned i = 0; i < sizeof others / sizeof *others; i++)
        faults += skips_the_lock(others[i]);
    printf(faults ? "%d faults\n" : "The passcode's tests are fine\n", faults);
    return faults != 0;
}
