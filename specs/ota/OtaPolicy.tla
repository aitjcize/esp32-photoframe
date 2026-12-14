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

\* ota_should_auto_install, for release builds (never a dev- build)
ShouldAutoInstall(automatic, current, latest, enabled, rolledBack) ==
    /\ automatic
    /\ current < latest
    /\ enabled
    /\ ~(rolledBack # 0 /\ latest = rolledBack)

\* ota_rolled_back_is_stale: a newer version runs. Running the rolled-back
\* version itself (installed again by hand) only forgets it once it proves
\* healthy (ota_trial_mark_healthy).
RolledBackIsStale(current, rolledBack) == current > rolledBack

=============================================================================
