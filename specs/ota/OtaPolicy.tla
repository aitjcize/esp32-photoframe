----------------------------- MODULE OtaPolicy -----------------------------
(* The decisions of main/ota_policy.c. A version is a number ordered like
   releases; 0 is a version NVS doesn't hold (the C reads "", which
   version_compare takes as 0.0.0). host_tests/test_ota_policy_spec.cpp checks
   the C against these, row by row (OtaPolicyTable). *)
EXTENDS Naturals

MaxCrashes == 3  \* OTA_TRIAL_MAX_CRASHES

\* ota_trial_decide: the action, and the crash count to store. Back where the
\* update started, a trial that ran (or a partition the bootloader marked
\* invalid) means the frame went back from it.
TrialDecide(running, current, from, fromVer, trialVer, hasInvalid, ran, crash, crashes) ==
    IF running = from /\ current = fromVer /\ (ran \/ hasInvalid)
    THEN [act |-> "ROLLED_BACK", crashes |-> crashes]
    ELSE IF running = from \/ current # trialVer
    THEN [act |-> "DROP", crashes |-> crashes]
    ELSE LET c == IF crash /\ crashes < 255 THEN crashes + 1 ELSE crashes
         IN [act |-> IF c < MaxCrashes THEN "CONTINUE" ELSE "ROLL_BACK", crashes |-> c]

\* Dev build identities are unordered. A tag deploy can put a release on
\* both channels. Only an explicit Dev opt-in can auto-replace a test build.
Offers(dev, curDev, nextDev, current, latest) ==
    IF nextDev THEN dev /\ (~curDev \/ current # latest)
    ELSE latest # 0 /\ (curDev \/ current < latest)

ChannelInstall(dev, curDev, nextDev, automatic, current, latest, enabled, blocked) ==
    /\ automatic /\ enabled /\ ~blocked
    /\ dev \/ ~curDev
    /\ Offers(dev, curDev, nextDev, current, latest)

(* Optional request fields use zero when absent. *)
TargetMatches(shown, version, requested, channel, latest, generation) ==
    /\ requested = 0 \/ requested = generation
    /\ (shown = 0 /\ version = 0) \/ (shown = channel /\ version = latest)

(* Only a legacy HA may omit both fields. The notification captured the
   channel generation before the reply, and reserve checks it after rotation. *)
HAInstall(shown, version, notified, captured, latest, generation) ==
    /\ captured # 0
    /\ (shown = 0 /\ version = 0) \/ (shown = notified /\ version # 0)
    /\ TargetMatches(shown, version, captured, notified, latest, generation)

ShouldAutoInstall(automatic, current, latest, enabled, rolledBack) ==
    ChannelInstall(FALSE, FALSE, FALSE, automatic, current, latest, enabled,
                   rolledBack # 0 /\ latest = rolledBack)

\* Only ordered release versions can supersede a rollback warning at boot.
CanForget(curDev, badDev, current, rolledBack) ==
    ~curDev /\ ~badDev /\ current > rolledBack

RolledBackIsStale(current, rolledBack) == CanForget(FALSE, FALSE, current, rolledBack)

=============================================================================
