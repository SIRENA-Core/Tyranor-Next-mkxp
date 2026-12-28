#ifndef MKXP_PAUSE_GATE_H
#define MKXP_PAUSE_GATE_H

/*
 * Pure pause/exit decision policy for SyncPoint::haltThreads().
 *
 * Upstream haltThreads() waits without a bound for the RGSS thread to reach
 * its frame sync point. On Android the app can pause/exit during startup, an
 * error message box, or a stuck script before that point is ever reached.
 * These decisions keep the event thread responsive:
 *  - Halted: RGSS reached the sync point and is safely parked;
 *  - Deferred: the wait timed out (startup/error-box/stuck script); the event
 *    thread returns without blocking and mainSync stays locked so the RGSS
 *    thread parks on its next sync point;
 *  - Aborted: termination was requested (rqTerm/rqTermAck); all sync locks
 *    must be released so the RGSS thread can exit.
 */

namespace mkxp_pause {

enum class HaltOutcome {
    Halted,
    Deferred,
    Aborted,
};

struct HaltPolicy {
    static bool abortBeforeWait(bool rqTerm, bool rqTermAck)
    {
        return rqTerm || rqTermAck;
    }

    static HaltOutcome afterWait(bool replyCompleted, bool rqTerm, bool rqTermAck)
    {
        if (replyCompleted)
            return HaltOutcome::Halted;
        if (rqTerm || rqTermAck)
            return HaltOutcome::Aborted;
        return HaltOutcome::Deferred;
    }

    static bool shouldKeepAudioPaused(HaltOutcome outcome)
    {
        return outcome == HaltOutcome::Halted || outcome == HaltOutcome::Deferred;
    }
};

} // namespace mkxp_pause

#endif // MKXP_PAUSE_GATE_H
