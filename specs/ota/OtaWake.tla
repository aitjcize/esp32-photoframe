------------------------------- MODULE OtaWake -------------------------------
(* A scheduled wake and the install it starts or lets run (main/main.c's
   deep_sleep_wake_main, main/ota_manager.c with the decisions in
   main/ota_wake.c): ota_wake_start_pending_update,
   the config window, ota_wait_for_install with its cancel, claim_finish in
   the install task, ota_restart_if_installed and its sleep_after flag, then
   the sleep (power_manager_enter_sleep, which tells Home Assistant first). An
   install from the web UI or Home Assistant can start while the server is up.
   s_install_cancelled, s_install_finishing and the state share
   ota_status_mutex, so each locked region is one step.
   The daily check has begun a try (main/ota_attempt.c) before this starts: NVS
   says it is due again soon, until something concludes it. *)
EXTENDS Naturals

CONSTANTS
    MaxLosses

VARIABLES
    wpc,        \* the wake
    ipc,        \* the install task: "none", "download", "claimed", "finished", "aborted"
    state,      \* ota_status.state: "idle", "busy" (DOWNLOADING/INSTALLING), "done", "error"
    cancelled, finishing, installed,
    boot,       \* the partition the bootloader starts: "old" or "new"
    sleepAfter, \* NVS sleep_after
    restarted,  \* the wake restarted into new firmware (not deep sleep)
    outcome,    \* how the wake ended: "", "deepSleep", "restart", "powerLoss"
    due,        \* NVS: the next automatic try, "soon" or in a day ("daily")
    auto,       \* the wake started the install by itself
    nextBoot,   \* what the boot after it does: "", "sleeps", "runs"
    losses

vars == <<wpc, ipc, state, cancelled, finishing, installed, boot, sleepAfter, restarted,
          outcome, nextBoot, losses, due, auto>>
tryVars == <<due, auto>>

Init ==
    /\ wpc = "pending" /\ ipc = "none" /\ state = "idle"
    /\ cancelled = FALSE /\ finishing = FALSE /\ installed = FALSE
    /\ boot = "old" /\ sleepAfter = FALSE /\ restarted = FALSE
    /\ outcome = "" /\ nextBoot = "" /\ losses = 0
    /\ due = "soon" /\ auto = FALSE

ServerUp == wpc \in {"window", "wait", "afterWait", "notify"}
\* s_installs_closed (ota_wake_admits): the wake is about to sleep
Closed == wpc \in {"waitFinish", "afterWait", "restart", "notify", "end"}

\* reserve(): an install starts only when nothing runs and nothing is installed
Start ==
    /\ ipc = "none" /\ state # "busy" /\ ~installed
    /\ ipc' = "download" /\ state' = "busy" /\ cancelled' = FALSE

\* ota_wake_start_pending_update: a release found, or HA asked. Without an install
\* the try is concluded (up to date, battery low), or left open (the check failed
\* or is still running).
WakeStart ==
    /\ wpc = "pending"
    /\ wpc' = "window"
    /\ \/ Start /\ auto' \in BOOLEAN /\ UNCHANGED due
       \/ UNCHANGED <<ipc, state, cancelled, auto>> /\ due' \in {"soon", "daily"}
    /\ UNCHANGED <<finishing, installed, boot, sleepAfter, restarted, outcome, nextBoot, losses>>

\* POST /api/ota/update, or HA's install, while the server is up
RemoteStart ==
    /\ ServerUp /\ outcome = "" /\ ~Closed
    /\ Start
    /\ UNCHANGED <<wpc, finishing, installed, boot, sleepAfter, restarted, outcome, nextBoot,
                   losses>>

WindowEnds ==
    /\ wpc = "window" /\ wpc' = "wait"
    /\ UNCHANGED <<ipc, state, cancelled, finishing, installed, boot, sleepAfter, restarted,
                   outcome, nextBoot, losses>>

\* ota_wait_for_install: the install ends, or the time runs out and an install
\* not yet finishing is cancelled; a finishing one is waited for
Wait ==
    /\ wpc = "wait"
    /\ \/ /\ state # "busy" /\ wpc' = "afterWait" /\ UNCHANGED cancelled
       \/ /\ state = "busy" /\ ~finishing          \* timed out
          /\ cancelled' = TRUE /\ wpc' = "afterWait"
       \/ /\ state = "busy" /\ finishing           \* timed out while finishing
          /\ wpc' = "waitFinish" /\ UNCHANGED cancelled
    /\ UNCHANGED <<ipc, state, finishing, installed, boot, sleepAfter, restarted, outcome,
                   nextBoot, losses>>

WaitFinish ==
    /\ wpc = "waitFinish" /\ state # "busy"
    /\ wpc' = "afterWait"
    /\ UNCHANGED <<ipc, state, cancelled, finishing, installed, boot, sleepAfter, restarted,
                   outcome, nextBoot, losses>>

\* ota_restart_if_installed
RestartIfInstalled ==
    /\ wpc = "afterWait"
    /\ IF installed
       THEN /\ sleepAfter' = TRUE /\ wpc' = "restart"
       ELSE /\ wpc' = "notify" /\ UNCHANGED sleepAfter
    /\ UNCHANGED <<ipc, state, cancelled, finishing, installed, boot, restarted, outcome,
                   nextBoot, losses>>

Restart ==
    /\ wpc = "restart"
    /\ wpc' = "end" /\ restarted' = TRUE /\ outcome' = "restart"
    /\ UNCHANGED <<ipc, state, cancelled, finishing, installed, boot, sleepAfter, nextBoot,
                   losses>>

\* power_manager_enter_sleep: Home Assistant is told, then deep sleep
DeepSleep ==
    /\ wpc = "notify"
    /\ wpc' = "end" /\ outcome' = "deepSleep"
    /\ UNCHANGED <<ipc, state, cancelled, finishing, installed, boot, sleepAfter, restarted,
                   nextBoot, losses>>

----------------------------------------------------------------------------
(* The install task *)

Downloaded ==   \* the image is written; claim_finish
    /\ ipc = "download" /\ outcome = ""
    /\ IF cancelled
       THEN ipc' = "aborted" /\ state' = "error" /\ UNCHANGED finishing
       ELSE ipc' = "claimed" /\ finishing' = TRUE /\ UNCHANGED state
    /\ UNCHANGED <<wpc, cancelled, installed, boot, sleepAfter, restarted, outcome, nextBoot,
                   losses>>

\* esp_https_ota_finish switches the boot partition; then s_installed,
\* ota_attempt_conclude, end_finish and the state
Finish ==
    /\ ipc = "claimed" /\ outcome = ""
    /\ boot' = "new" /\ ipc' = "finished"
    /\ UNCHANGED <<wpc, state, cancelled, finishing, installed, sleepAfter, restarted, outcome,
                   nextBoot, losses>>

Done ==
    /\ ipc = "finished" /\ outcome = ""
    /\ installed' = TRUE /\ finishing' = FALSE /\ state' = "done" /\ ipc' = "none"
    /\ due' = "daily"
    /\ UNCHANGED <<wpc, cancelled, boot, sleepAfter, restarted, outcome, nextBoot, losses, auto>>

PowerLoss ==
    /\ losses < MaxLosses /\ outcome = ""
    /\ wpc' = "end" /\ outcome' = "powerLoss" /\ losses' = losses + 1
    /\ UNCHANGED <<ipc, state, cancelled, finishing, installed, boot, sleepAfter, restarted,
                   nextBoot>>

\* The next boot: ota_take_sleep_after_update decides whether it sleeps
NextBoot ==
    /\ outcome # "" /\ nextBoot = ""
    \* ota_wake_sleeps_after: only after a software restart (ESP_RST_SW)
    /\ nextBoot' = IF sleepAfter /\ outcome = "restart" THEN "sleeps" ELSE "runs"
    /\ UNCHANGED <<wpc, ipc, state, cancelled, finishing, installed, boot, sleepAfter,
                   restarted, outcome, losses>>

Next ==
    \/ WakeStart \/ Done
    \/ /\ \/ RemoteStart \/ WindowEnds \/ Wait \/ WaitFinish
          \/ RestartIfInstalled \/ Restart \/ DeepSleep
          \/ Downloaded \/ Finish \/ PowerLoss \/ NextBoot
       /\ UNCHANGED tryVars

Spec == Init /\ [][Next]_vars /\ WF_vars(Next)

----------------------------------------------------------------------------
(* Properties *)

\* Never deep sleep into new firmware: it would wake on the old image's RTC
\* memory, and without sleep_after
NoSleepIntoNewFirmware == outcome = "deepSleep" => boot = "old"

\* Only the restart after an install sleeps straight away; a power-on after a
\* power loss runs (the owner may be holding the frame)
OnlyTheRestartSleeps == nextBoot = "sleeps" => outcome = "restart"

\* An automatic install that didn't happen, whatever stopped it, is tried again soon
CutShortTriedSoon == (outcome # "" /\ auto /\ boot = "old") => due = "soon"

\* The wake ends
WakeEnds == <>(outcome # "")

=============================================================================
