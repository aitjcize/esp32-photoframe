------------------------------ MODULE OtaUpdate ------------------------------
(* Updates, the trial of new firmware and rollback (main/ota_manager.c and
   main/ota_trial.c), across reboots, deep sleep, crashes and power loss at any
   step.

   What survives a reset: both app slots, otadata (which slot boots, and each
   entry's rollback state) and the "ota" NVS keys. Every flash write is a step
   of its own (an NVS key, an otadata sector, a slot), so a power loss can fall
   between any two. Versions are numbers ordered like releases; 0 is an erased
   or partly written slot, or a key NVS doesn't hold. *)
EXTENDS Naturals, Sequences, FiniteSets, OtaPolicy

CONSTANTS
    MaxVersion,          \* releases 1..MaxVersion; the frame starts on 1
    BadEarly,            \* versions that crash before ota_manager_init
    BadLate,             \* versions that crash after it, before proving healthy
    RollbackBootloader,  \* the bootloader reverts an unconfirmed image
    MaxPowerLoss,
    MaxManualInstall     \* installs asked for in the web UI, which skip the
                         \* rolled-back check by design

Bad == BadEarly \cup BadLate
Slots == {0, 1}
NoSlot == 2
Other(s) == 1 - s
Versions == 1..MaxVersion

\* esp_ota_img_states_t; "UNDEF" is an entry written without rollback states
EntryStates == {"UNDEF", "NEW", "PENDING", "VALID", "ABORTED"}

VARIABLES
    img,        \* [Slots -> 0..MaxVersion]
    ota,        \* otadata: two sectors [seq, st]; slot = (seq - 1) % 2, seq 0 = blank
    nvs,        \* the "ota" namespace
    latest,     \* newest release published
    running,    \* slot running, NoSlot in the bootloader
    pc,         \* "boot", "trial", "early" (before ota_manager_init), "up", "bricked"
    bootOps,    \* what ota_trial_on_boot still has to write
    inst,       \* the install task's remaining steps
    hl,         \* ota_mark_healthy's remaining steps
    lock,       \* ota_status_mutex: "", "inst" or "hl"
    trialActive,\* s_trial_active
    installed,  \* s_installed
    crashReset, \* the last reset was a crash (reset_was_crash)
    powerLoss,
    manual,
    \* ghosts, for the properties
    crashed,    \* versions that crashed on this frame
    reinstalled \* an automatic install of one of them

vars == <<img, ota, nvs, latest, running, pc, bootOps, inst, hl, lock, trialActive,
          installed, crashReset, powerLoss, manual, crashed, reinstalled>>

TypeOK ==
    /\ img \in [Slots -> 0..MaxVersion]
    /\ ota \in [1..2 -> [seq : 0..4, st : EntryStates]]
    /\ nvs \in [from : Slots \cup {NoSlot}, fromVer : 0..MaxVersion, ver : 0..MaxVersion,
                crashes : 0..MaxCrashes, ran : 0..1, rb : 0..MaxVersion]
    /\ running \in Slots \cup {NoSlot}
    /\ pc \in {"boot", "trial", "early", "up", "bricked"}

-----------------------------------------------------------------------------
(* otadata, as the bootloader and esp_ota_ops read and write it *)

SlotOf(e) == (ota[e].seq - 1) % 2
\* bootloader_common_ota_select_valid
EntryValid(e) == ota[e].seq > 0 /\ ota[e].st \notin {"ABORTED"}
\* bootloader_common_get_active_otadata: the valid entry with the higher seq
Active == IF \E e \in 1..2 : EntryValid(e)
          THEN CHOOSE e \in 1..2 : EntryValid(e) /\
                   \A f \in 1..2 : EntryValid(f) => ota[f].seq <= ota[e].seq
          ELSE 0

\* esp_ota_set_boot_partition (esp_rewrite_ota_data): refuses an image that
\* doesn't verify; else marks the active sector NEW if it is already this slot's,
\* or writes the other sector with the next seq that maps to the slot.
\* Seqs are kept small: only their order and parity matter.
SetBoot(s) ==
    IF img[s] = 0 THEN ota
    ELSE IF Active = 0 THEN [ota EXCEPT ![1] = [seq |-> s + 1, st |-> "NEW"],
                                        ![2] = [seq |-> 0, st |-> "UNDEF"]]
    ELSE IF SlotOf(Active) = s THEN [ota EXCEPT ![Active].st = "NEW"]
    ELSE LET a == Active
             n == IF (ota[a].seq % 2) = s THEN ota[a].seq + 1 ELSE ota[a].seq + 2
             w == 3 - a
             o == [ota EXCEPT ![w] = [seq |-> n, st |-> "NEW"]]
         IN IF o[a].seq > 2 /\ o[w].seq > 2
            THEN [e \in 1..2 |-> [o[e] EXCEPT !.seq = @ - 2]]
            ELSE o

\* esp_ota_get_last_invalid_partition, which also wants the image to verify
HasInvalid == \E e \in 1..2 : ota[e].seq > 0 /\ ota[e].st = "ABORTED" /\ img[SlotOf(e)] # 0

\* esp_ota_invalidate_inactive_ota_data_slot, which esp_ota_begin calls: erases
\* the sector that isn't active, unless it is the running slot's
InvalidateInactive ==
    IF Active = 0 THEN ota
    ELSE LET i == 3 - Active
         IN IF ota[i].seq = 0 \/ SlotOf(i) = running THEN ota
            ELSE [ota EXCEPT ![i] = [seq |-> 0, st |-> "UNDEF"]]

\* The entry esp_ota_get_state_partition finds for the running slot (0: none)
RunningEntry == IF \E e \in 1..2 : ota[e].seq > 0 /\ SlotOf(e) = running
                THEN CHOOSE e \in 1..2 : ota[e].seq > 0 /\ SlotOf(e) = running
                ELSE 0

-----------------------------------------------------------------------------

Init ==
    /\ img = [s \in Slots |-> IF s = 0 THEN 1 ELSE 0]
    /\ ota = [e \in 1..2 |-> IF e = 1 THEN [seq |-> 1, st |-> "VALID"]
                                        ELSE [seq |-> 0, st |-> "UNDEF"]]
    /\ nvs = [from |-> NoSlot, fromVer |-> 0, ver |-> 0, crashes |-> 0, ran |-> 0, rb |-> 0]
    /\ latest = 1
    /\ running = NoSlot
    /\ pc = "boot"
    /\ bootOps = <<>>
    /\ inst = <<>>
    /\ hl = <<>>
    /\ lock = ""
    /\ trialActive = FALSE
    /\ installed = FALSE
    /\ crashReset = FALSE
    /\ powerLoss = 0
    /\ manual = 0
    /\ crashed = {}
    /\ reinstalled = FALSE

Current == img[running]

\* Everything in RAM is gone; flash keeps what was written
Reset(crash) ==
    /\ running' = NoSlot
    /\ pc' = "boot"
    /\ bootOps' = <<>>
    /\ inst' = <<>>
    /\ hl' = <<>>
    /\ lock' = ""
    /\ trialActive' = FALSE
    /\ installed' = FALSE
    /\ crashReset' = crash

\* The bootloader picks the active entry. With rollback, a NEW image becomes
\* PENDING and boots; a PENDING one (it never confirmed) is ABORTED and the
\* other boots. A slot that doesn't verify falls back to the other.
Boot ==
    /\ pc = "boot"
    /\ LET a0 == Active
           pending == RollbackBootloader /\ a0 # 0 /\ ota[a0].st = "PENDING"
           o1 == IF pending THEN [ota EXCEPT ![a0].st = "ABORTED"] ELSE ota
           a1 == IF pending
                 THEN IF ota[3 - a0].seq > 0 /\ ota[3 - a0].st # "ABORTED" THEN 3 - a0 ELSE 0
                 ELSE a0
           o2 == IF RollbackBootloader /\ a1 # 0 /\ o1[a1].st = "NEW"
                 THEN [o1 EXCEPT ![a1].st = "PENDING"] ELSE o1
           want == IF a1 = 0 THEN 0 ELSE (o1[a1].seq - 1) % 2
           s == IF img[want] # 0 THEN want ELSE Other(want)
       IN /\ ota' = o2
          /\ IF img[s] = 0
             THEN pc' = "bricked" /\ UNCHANGED running
             ELSE pc' = "trial" /\ running' = s
    /\ UNCHANGED <<img, nvs, latest, bootOps, inst, hl, lock, trialActive, installed,
                   crashReset, powerLoss, manual, crashed, reinstalled>>

EndTrial == <<[k |-> "from", v |-> NoSlot], [k |-> "fromVer", v |-> 0],
              [k |-> "ver", v |-> 0], [k |-> "crashes", v |-> 0], [k |-> "ran", v |-> 0]>>

\* ota_trial_on_boot: decides from what NVS holds, then writes key by key
Trial ==
    /\ pc = "trial"
    /\ bootOps = <<>>
    /\ LET staleRb == nvs.rb # 0 /\ RolledBackIsStale(Current, nvs.rb)
           clearRb == IF staleRb THEN <<[k |-> "rb", v |-> 0]>> ELSE <<>>
           d == TrialDecide(running, Current, nvs.from, nvs.fromVer, nvs.ver, HasInvalid,
                            nvs.ran = 1, crashReset, nvs.crashes)
           ops == IF nvs.from = NoSlot THEN <<>>
                  ELSE CASE d.act = "ROLLED_BACK" ->
                              (IF nvs.ver # 0 THEN <<[k |-> "rb", v |-> nvs.ver]>> ELSE <<>>)
                              \o EndTrial
                         [] d.act = "DROP" -> EndTrial
                         [] d.act = "CONTINUE" ->
                              \* The trial firmware ran: ota_trial_boot's mark
                              <<[k |-> "crashes", v |-> d.crashes], [k |-> "ran", v |-> 1],
                                [k |-> "active", v |-> 1]>>
                         [] d.act = "ROLL_BACK" ->
                              IF img[nvs.from] # 0
                              \* rolled_back before the switch; the trial stays for
                              \* the previous firmware to drop
                              THEN <<[k |-> "rb", v |-> nvs.ver], [k |-> "setboot", v |-> nvs.from],
                                     [k |-> "restart", v |-> 0]>>
                              \* Can't switch: the version remembered before comes back
                              ELSE <<[k |-> "rb", v |-> nvs.ver],
                                     [k |-> "rb", v |-> IF staleRb THEN 0 ELSE nvs.rb]>>
                                   \o EndTrial
           \* Back where the update started: confirmed before anything ends the trial
           confirm == IF nvs.from = running THEN <<[k |-> "confirm", v |-> 0]>> ELSE <<>>
       IN bootOps' = clearRb \o confirm \o ops \o <<[k |-> "done", v |-> 0]>>
    /\ UNCHANGED <<img, ota, nvs, latest, running, pc, inst, hl, lock, trialActive, installed,
                   crashReset, powerLoss, manual, crashed, reinstalled>>

\* One write of a step list: an NVS key, otadata, or a RAM flag
Apply(op) ==
    /\ nvs' = IF op.k \in {"from", "fromVer", "ver", "crashes", "ran", "rb"}
              THEN [nvs EXCEPT ![op.k] = op.v] ELSE nvs
    /\ ota' = CASE op.k = "setboot" -> SetBoot(op.v)
                [] op.k = "confirm" /\ RunningEntry # 0 /\ ota[RunningEntry].st = "PENDING" ->
                     [ota EXCEPT ![RunningEntry].st = "VALID"]
                [] OTHER -> ota
    /\ UNCHANGED crashed

BootStep ==
    /\ pc = "trial"
    /\ bootOps # <<>>
    /\ LET op == Head(bootOps) IN
       IF op.k = "restart" THEN Reset(FALSE) /\ UNCHANGED <<nvs, ota, crashed>>
       ELSE /\ Apply(op)
            /\ bootOps' = Tail(bootOps)
            /\ trialActive' = (trialActive \/ op.k = "active")
            /\ pc' = IF op.k = "done" THEN "early" ELSE pc
            /\ UNCHANGED <<running, inst, hl, lock, installed, crashReset>>
    /\ UNCHANGED <<img, latest, powerLoss, manual, reinstalled>>

\* ota_manager_init: confirms an image the bootloader has pending (and starts
\* the trial timer, which is MarkHealthy below)
InitOta ==
    /\ pc = "early"
    /\ Current \notin BadEarly
    /\ pc' = "up"
    /\ ota' = IF RunningEntry # 0 /\ ota[RunningEntry].st = "PENDING"
              THEN [ota EXCEPT ![RunningEntry].st = "VALID"] ELSE ota
    /\ UNCHANGED <<img, nvs, latest, running, bootOps, inst, hl, lock, trialActive, installed,
                   crashReset, powerLoss, manual, crashed, reinstalled>>

Crash ==
    /\ \/ pc = "early" /\ Current \in BadEarly
       \/ pc = "up" /\ Current \in BadLate
    /\ Reset(TRUE)
    /\ crashed' = crashed \cup {Current}
    /\ UNCHANGED <<img, ota, nvs, latest, powerLoss, manual, reinstalled>>

\* Good firmware gets through a rotation, or stays up OTA_TRIAL_HEALTHY_SEC
\* (ota_trial_mark_healthy), which also forgets a rolled-back version it is
MarkHealthy ==
    /\ pc = "up"
    /\ Current \notin Bad
    /\ trialActive \/ nvs.rb = Current
    /\ hl = <<>>
    /\ lock = ""
    /\ lock' = "hl"
    /\ trialActive' = FALSE
    /\ hl' = (IF nvs.rb = Current THEN <<[k |-> "rb", v |-> 0]>> ELSE <<>>)
             \o (IF trialActive THEN EndTrial ELSE <<>>) \o <<[k |-> "unlock", v |-> 0]>>
    /\ UNCHANGED <<img, ota, nvs, latest, running, pc, bootOps, inst, installed, crashReset,
                   powerLoss, manual, crashed, reinstalled>>

HealthyStep ==
    /\ pc = "up"
    /\ hl # <<>>
    /\ LET op == Head(hl) IN
       /\ nvs' = IF op.k = "unlock" THEN nvs ELSE [nvs EXCEPT ![op.k] = op.v]
       /\ lock' = IF op.k = "unlock" THEN "" ELSE lock
    /\ hl' = Tail(hl)
    /\ UNCHANGED <<img, ota, latest, running, pc, bootOps, inst, trialActive, installed,
                   crashReset, powerLoss, manual, crashed, reinstalled>>

\* ota_update_task / ota_install_upload: esp_ota_begin on the other slot, the
\* image, start_trial under the mutex, then esp_ota_end with the boot switch,
\* and the restart
InstallSteps(v) ==
    LET t == Other(running) IN
    <<[k |-> "erase", v |-> t], [k |-> "invalidate", v |-> 0], [k |-> "write", v |-> <<t, v>>], [k |-> "claim", v |-> 0],
      [k |-> "lock", v |-> 0], [k |-> "inactive", v |-> 0], [k |-> "ran", v |-> 0],
      [k |-> "from", v |-> running], [k |-> "fromVer", v |-> Current],
      [k |-> "ver", v |-> v], [k |-> "crashes", v |-> 0],
      [k |-> "unlock", v |-> 0],
      [k |-> "setboot", v |-> t], [k |-> "installed", v |-> 0], [k |-> "restart", v |-> 0]>>

StartInstall ==
    /\ pc = "up"
    /\ inst = <<>>
    /\ ~installed
    \* Not while on trial: the install would overwrite the partition it goes back to
    /\ ~trialActive
    /\ \/ ShouldAutoInstall(TRUE, Current, latest, TRUE, nvs.rb)
          /\ reinstalled' = (reinstalled \/ latest \in crashed)
          /\ UNCHANGED manual
       \/ manual < MaxManualInstall /\ Current < latest
          /\ manual' = manual + 1
          /\ UNCHANGED reinstalled
    /\ inst' = InstallSteps(latest)
    /\ UNCHANGED <<img, ota, nvs, latest, running, pc, bootOps, hl, lock, trialActive, installed,
                   crashReset, powerLoss, crashed>>

InstallStep ==
    /\ pc = "up"
    /\ inst # <<>>
    /\ LET op == Head(inst) IN
       /\ op.k = "lock" => lock = ""
       /\ IF op.k = "restart" THEN Reset(FALSE) /\ UNCHANGED <<img, ota, nvs>>
          ELSE /\ img' = CASE op.k = "erase" -> [img EXCEPT ![op.v] = 0]
                           [] op.k = "write" -> [img EXCEPT ![op.v[1]] = op.v[2]]
                           [] OTHER -> img
               /\ ota' = CASE op.k = "setboot" -> SetBoot(op.v)
                           [] op.k = "invalidate" -> InvalidateInactive
                           [] OTHER -> ota
               /\ nvs' = IF op.k \in {"from", "fromVer", "ver", "crashes", "ran"}
                         THEN [nvs EXCEPT ![op.k] = op.v] ELSE nvs
               /\ lock' = CASE op.k = "lock" -> "inst"
                            [] op.k = "unlock" -> ""
                            [] OTHER -> lock
               /\ trialActive' = IF op.k = "inactive" THEN FALSE ELSE trialActive
               /\ installed' = (installed \/ op.k = "installed")
               /\ inst' = Tail(inst)
               /\ UNCHANGED <<running, pc, bootOps, hl, crashReset>>
    /\ UNCHANGED <<latest, powerLoss, manual, crashed, reinstalled>>

\* A release may be published at any time
Publish ==
    /\ latest < MaxVersion
    /\ latest' = latest + 1
    /\ UNCHANGED <<img, ota, nvs, running, pc, bootOps, inst, hl, lock, trialActive, installed,
                   crashReset, powerLoss, manual, crashed, reinstalled>>

\* A wake ends: an install not yet finishing is cancelled (ota_wait_for_install);
\* one past claim_finish is waited for, and restarts the frame itself
DeepSleep ==
    /\ pc = "up"
    /\ \/ inst = <<>>
       \/ inst # <<>> /\ Head(inst).k \in {"erase", "invalidate", "write", "claim"}
    /\ Reset(FALSE)
    /\ UNCHANGED <<img, ota, nvs, latest, powerLoss, manual, crashed, reinstalled>>

\* The sector the next otadata write rewrites, if one is due (0: none)
SetBootSector(s) == IF img[s] = 0 THEN 0
                    ELSE IF Active = 0 THEN 1
                    ELSE IF SlotOf(Active) = s THEN Active
                    ELSE 3 - Active
ConfirmSector == IF RunningEntry # 0 /\ ota[RunningEntry].st = "PENDING" THEN RunningEntry ELSE 0
NextOtadataWrite ==
    CASE pc = "boot" ->
             IF RollbackBootloader /\ Active # 0 /\ ota[Active].st \in {"NEW", "PENDING"}
             THEN Active ELSE 0
      [] pc = "trial" /\ bootOps # <<>> /\ Head(bootOps).k = "setboot" ->
             SetBootSector(Head(bootOps).v)
      [] pc = "trial" /\ bootOps # <<>> /\ Head(bootOps).k = "confirm" -> ConfirmSector
      [] pc = "early" -> ConfirmSector
      [] pc = "up" /\ inst # <<>> /\ Head(inst).k = "setboot" -> SetBootSector(Head(inst).v)
      [] OTHER -> 0

\* Every otadata write (bootloader_utility's write_otadata, esp_ota_ops'
\* rewrite_ota_seq) erases the sector, then writes it: power lost in between
\* leaves it blank
TornOtadataWrite ==
    /\ powerLoss < MaxPowerLoss
    /\ NextOtadataWrite # 0
    /\ ota' = [ota EXCEPT ![NextOtadataWrite] = [seq |-> 0, st |-> "UNDEF"]]
    /\ powerLoss' = powerLoss + 1
    /\ Reset(FALSE)
    /\ UNCHANGED <<img, nvs, latest, manual, crashed, reinstalled>>

PowerLoss ==
    /\ pc # "bricked"
    /\ powerLoss < MaxPowerLoss
    /\ powerLoss' = powerLoss + 1
    /\ Reset(FALSE)
    /\ UNCHANGED <<img, ota, nvs, latest, manual, crashed, reinstalled>>

Next ==
    \/ Boot \/ Trial \/ BootStep \/ InitOta \/ Crash
    \/ MarkHealthy \/ HealthyStep \/ StartInstall \/ InstallStep
    \/ Publish \/ DeepSleep \/ PowerLoss \/ TornOtadataWrite

\* The firmware's own steps always run; the frame may stay up forever, and
\* updates, releases, sleep and power loss are up to the world
Fairness ==
    /\ WF_vars(Boot) /\ WF_vars(Trial) /\ WF_vars(BootStep) /\ WF_vars(InitOta)
    /\ SF_vars(Crash) /\ WF_vars(HealthyStep) /\ WF_vars(InstallStep)
    /\ WF_vars(MarkHealthy)

Spec == Init /\ [][Next]_vars /\ Fairness

-----------------------------------------------------------------------------
(* Properties *)

\* The bootloader always finds a whole image to boot
NeverBricked == pc # "bricked"

\* An automatic update never installs a version that crashed on this frame (one
\* the bootloader reverted only for a power loss may come back)
NoAutoReinstallOfCrashed == ~reinstalled

\* Bad firmware never stays: the frame ends up on a version that works
EventuallyGood == <>[](running # NoSlot => Current \notin Bad)

(* Not checked, and false: a power loss during a good release's first boot,
   before ota_manager_init confirms it, has a rollback bootloader revert it, and
   automatic updates then skip that release until the next one. *)
OnlyBadRolledBack == nvs.rb \in {0} \cup Bad

=============================================================================
