------------------------------ MODULE WifiSetup ------------------------------
(* Wi-Fi setup and the STA / hotspot modes, as the NVS keys hold them across
   restarts and power loss: the boot's choice (main/main.c), the setup AP and
   its HTTP and BLE saves (main/wifi_provisioning.c), the wake-key hold, wifi.txt on the
   SD card, the mode switch (wifi_mode_handler in main/http_server.c) and the
   credential change in main/config_apply.c, with the writes of
   main/wifi_store.c and config_manager_set_wifi_credentials. Each NVS key is one write, in the C's order; power can
   fail between any two. Networks and the radio are abstract: a pair in
   GoodPairs joins, the test before a save (wifi_provisioning_test_sta,
   wifi_manager_connect) refuses any other. *)
EXTENDS Naturals, Sequences

CONSTANTS
    SdFile,      \* wifi.txt on the SD card: "none", "good" or "bad" (a wrong password)
    Persistent,  \* storage that outlives a restart (storage_has_persistent_storage)
    MaxActs,     \* owner actions, to bound the search
    MaxLosses,   \* power losses
    MaxPw        \* passwords drawn

None == "none"
GoodPairs == {<<"H", "h">>, <<"N", "n">>}
SdPair == CASE SdFile = "good" -> <<"N", "n">>
            [] SdFile = "bad" -> <<"N", "x">>
            [] OTHER -> <<>>

VARIABLES
    waitRelease, \* shared Wake still held from boot (button_task)
    nvs,       \* [ssid, pass, mode, sp (setup password), hp (hotspot password),
               \*  pending (QR), skipSd (wifi.txt waits for setup)]
    pc,        \* "boot", "busy", or settled: "setup", "sta", "hotspot"
    hq,        \* NVS writes the running task still has to make
    after,     \* what that task does once they are made
    mq,        \* the setup loop's writes (it runs beside /save)
    mafter,
    ap,        \* password of the AP that is up (0: none)
    panel,     \* what the e-paper shows; it outlives restarts
    newPw,     \* hotspot_password() drew one this boot
    replyPw,   \* the password POST /api/wifi/mode replies with
    staCreds,  \* the pair the station uses
    draws, acts, losses,
    \* ghosts
    known,     \* passwords the owner's phone holds
    entered,   \* pairs the owner gave the frame (typed and tested, or wifi.txt)
    holdFrom,  \* what the frame booted as when the wake key was held, or <<>>
    forgot     \* a hold made all its writes

frame == <<nvs, pc, hq, after, mq, mafter, ap, panel, newPw, replyPw, staCreds,
          draws, acts, losses, known, entered, holdFrom, forgot>>

vars == <<frame, waitRelease>>

W(k, v) == [k |-> k, v |-> v]
Apply(n, w) == [n EXCEPT ![w.k] = w.v]
QR(kind, pw) == [qr |-> kind, pw |-> pw]
Photo == QR("none", 0)

\* wifi_provisioning_is_provisioned
Provisioned(n) == n.mode = "hotspot" \/ (n.ssid # None /\ n.pass # None)

\* What a boot comes up as
Boots(n) == IF n.mode = "hotspot" THEN <<"hotspot">>
            ELSE IF Provisioned(n) THEN <<"sta", n.ssid, n.pass>>
            ELSE <<"setup">>

\* The C's write orders
\* config_manager_set_wifi_credentials (setup, the mode switch, config_apply.c)
SaveCreds(p) == <<W("ssid", None), W("pass", p[2]), W("ssid", p[1])>>
\* wifi_store_forget
Forget == <<W("skipSd", TRUE), W("sp", 0), W("ssid", None), W("pass", None),
            W("ssid", None), W("mode", "sta")>>
\* wifi_store_setup_done
SetupDone == <<W("skipSd", FALSE), W("sp", 0)>>

Init ==
    /\ waitRelease = FALSE
    /\ nvs = [ssid |-> None, pass |-> None, mode |-> "sta", sp |-> 0, hp |-> 0,
              pending |-> FALSE, skipSd |-> FALSE]
    /\ pc = "boot"
    /\ hq = <<>> /\ after = "none" /\ mq = <<>> /\ mafter = "none"
    /\ ap = 0 /\ panel = Photo /\ newPw = FALSE /\ replyPw = 0
    /\ staCreds = <<>>
    /\ draws = 0 /\ acts = 0 /\ losses = 0
    /\ known = {} /\ entered = {} /\ holdFrom = <<>> /\ forgot = FALSE

Idle == hq = <<>> /\ after = "none" /\ mq = <<>> /\ mafter = "none"

\* esp_restart, a deep-sleep wake or power back on: RAM is gone
Down ==
    /\ pc' = "boot"
    /\ hq' = <<>> /\ after' = "none" /\ mq' = <<>> /\ mafter' = "none"
    /\ ap' = 0 /\ newPw' = FALSE /\ replyPw' = 0 /\ staCreds' = <<>>

----------------------------------------------------------------------------
(* The frame *)

Boot ==
    /\ pc = "boot"
    \* A BLE pulse can still hold a shared Wake key when button_task starts.
    /\ waitRelease' \in (IF Provisioned(nvs) THEN BOOLEAN ELSE {FALSE})
    /\ IF ~Provisioned(nvs)
       THEN IF SdPair # <<>> /\ ~nvs.skipSd
            THEN \* wifi.txt: saved, then a restart to join it
                 /\ hq' = SaveCreds(SdPair) /\ after' = "restart"
                 /\ entered' = entered \cup {SdPair}
                 /\ pc' = "busy"
                 /\ UNCHANGED <<draws, newPw>>
            ELSE IF nvs.sp = 0
            THEN \* get_setup_ap_password draws and keeps one
                 /\ draws < MaxPw
                 /\ hq' = <<W("sp", draws + 1)>> /\ after' = "setupUp"
                 /\ draws' = draws + 1
                 /\ pc' = "busy"
                 /\ UNCHANGED <<entered, newPw>>
            ELSE /\ hq' = <<>> /\ after' = "setupUp"
                 /\ pc' = "busy"
                 /\ UNCHANGED <<entered, draws, newPw>>
       ELSE IF nvs.mode = "hotspot"
       THEN IF nvs.hp = 0
            THEN \* hotspot_password draws one on first use
                 /\ draws < MaxPw
                 /\ hq' = <<W("hp", draws + 1)>> /\ after' = "hotspotUp"
                 /\ draws' = draws + 1 /\ newPw' = TRUE
                 /\ pc' = "busy"
                 /\ UNCHANGED entered
            ELSE /\ hq' = <<>> /\ after' = "hotspotUp"
                 /\ pc' = "busy"
                 /\ UNCHANGED <<entered, draws, newPw>>
       ELSE /\ pc' = "sta"
            /\ staCreds' = <<nvs.ssid, nvs.pass>>
            /\ UNCHANGED <<hq, after, entered, draws, newPw>>
    /\ UNCHANGED <<nvs, mq, mafter, ap, panel, replyPw, acts, losses, known,
                   holdFrom, forgot>>
    /\ (pc' # "sta") => UNCHANGED staCreds

\* One NVS write of the running task, or of the setup loop
Step ==
    /\ hq # <<>>
    /\ nvs' = Apply(nvs, Head(hq))
    /\ hq' = Tail(hq)
    /\ UNCHANGED <<pc, after, mq, mafter, ap, panel, newPw, replyPw, staCreds,
                   draws, acts, losses, known, entered, holdFrom, forgot>>

MStep ==
    /\ mq # <<>>
    /\ nvs' = Apply(nvs, Head(mq))
    /\ mq' = Tail(mq)
    /\ UNCHANGED <<pc, hq, after, mafter, ap, panel, newPw, replyPw, staCreds,
                   draws, acts, losses, known, entered, holdFrom, forgot>>

\* start_softap, then the setup screen with the AP's join QR
SetupUp ==
    /\ ap' = nvs.sp
    /\ panel' = QR("setup", nvs.sp)
    /\ pc' = "setup"
    /\ after' = "none"
    /\ holdFrom' = <<>> /\ forgot' = FALSE
    /\ UNCHANGED <<nvs, hq, mq, mafter, newPw, replyPw, staCreds, draws, acts,
                   losses, known, entered>>

\* start_standalone_hotspot: wifi_mode_show_hotspot_qr. A QR on the panel is
\* scanned by the owner, who is standing at the frame.
HotspotUp ==
    LET show == newPw \/ (nvs.pending /\ Persistent)
    IN /\ ap' = nvs.hp
       /\ panel' = IF show THEN QR("hotspot", nvs.hp) ELSE panel
       /\ known' = IF show THEN known \cup {nvs.hp} ELSE known
       /\ hq' = IF show # nvs.pending THEN <<W("pending", show)>> ELSE <<>>
       /\ after' = "none"
       /\ pc' = "hotspot"
       /\ UNCHANGED <<nvs, mq, mafter, newPw, replyPw, staCreds, draws, acts,
                      losses, entered, holdFrom, forgot>>

\* The running task finished its writes
Continue ==
    /\ hq = <<>>
    /\ after # "none"
    /\ \/ /\ after = "restart"
          /\ Down
          /\ UNCHANGED <<nvs, panel, draws, acts, losses, known, entered,
                         holdFrom, forgot>>
       \/ /\ after = "forgot"
          /\ Down /\ forgot' = TRUE
          /\ UNCHANGED <<nvs, panel, draws, acts, losses, known, entered, holdFrom>>
       \/ after = "setupUp" /\ SetupUp
       \/ after = "hotspotUp" /\ HotspotUp
       \/ /\ after = "reply"
          /\ known' = known \cup {replyPw}
          /\ hq' = <<W("mode", "hotspot")>> /\ after' = "restart"
          /\ UNCHANGED <<nvs, pc, mq, mafter, ap, panel, newPw, replyPw,
                         staCreds, draws, acts, losses, entered, holdFrom, forgot>>
       \/ /\ after = "replySta"
          /\ hq' = <<W("mode", "sta")>> /\ after' = "restart"
          /\ UNCHANGED <<nvs, pc, mq, mafter, ap, panel, newPw, replyPw,
                         staCreds, draws, acts, losses, known, entered, holdFrom,
                         forgot>>

\* app_main's setup loop: once provisioned, forget the setup password and
\* restart, whatever /save is still doing
SetupPoll ==
    /\ pc = "setup"
    /\ mq = <<>> /\ mafter = "none"
    /\ Provisioned(nvs)
    /\ mq' = SetupDone /\ mafter' = "restart"
    /\ UNCHANGED <<nvs, pc, hq, after, ap, panel, newPw, replyPw, staCreds,
                   draws, acts, losses, known, entered, holdFrom, forgot>>

SetupRestart ==
    /\ mq = <<>> /\ mafter = "restart"
    /\ Down
    /\ UNCHANGED <<nvs, panel, draws, acts, losses, known, entered, holdFrom, forgot>>

\* Auto-sleep, then a wake. A hotspot session puts the picture back over its
\* QR (restore_photo_before_sleep).
Sleep ==
    /\ pc \in {"setup", "sta", "hotspot"}
    /\ Idle
    /\ IF pc = "hotspot" /\ panel.qr = "hotspot"
       THEN /\ hq' = <<W("pending", FALSE)>> /\ after' = "restart"
            /\ panel' = Photo
            /\ UNCHANGED <<pc, mq, mafter, ap, newPw, replyPw, staCreds>>
       ELSE /\ Down /\ UNCHANGED panel
    /\ UNCHANGED <<nvs, draws, acts, losses, known, entered, holdFrom, forgot>>

PowerLoss ==
    /\ losses < MaxLosses
    /\ pc # "boot"
    /\ Down
    /\ losses' = losses + 1
    /\ UNCHANGED <<nvs, panel, draws, acts, known, entered, holdFrom, forgot>>

----------------------------------------------------------------------------
(* The owner *)

\* Setup takes one /save: the setup loop restarts within a second of it
Act == /\ pc \in {"setup", "sta", "hotspot"}
       /\ Idle
       /\ ~(pc = "setup" /\ Provisioned(nvs))
       /\ acts < MaxActs
       /\ acts' = acts + 1

\* HTTP /save and authenticated BLE saves share one task and save_form.
\* With a network: tested, saved, mode STA
SetupSaveSta(p) ==
    /\ Act /\ pc = "setup"
    /\ hq' = SaveCreds(p) \o <<W("mode", "sta")>>
    /\ known' = known \cup {ap}
    /\ entered' = entered \cup {p}
    /\ UNCHANGED <<nvs, pc, after, mq, mafter, ap, panel, newPw, replyPw,
                   staCreds, draws, losses, holdFrom, forgot>>

\* /save choosing the hotspot: keeps the setup password, which the phone holds
SetupSaveHotspot ==
    /\ Act /\ pc = "setup"
    /\ hq' = <<W("hp", ap), W("mode", "hotspot")>>
    /\ known' = known \cup {ap}
    /\ UNCHANGED <<nvs, pc, after, mq, mafter, ap, panel, newPw, replyPw,
                   staCreds, draws, losses, entered, holdFrom, forgot>>

\* POST /api/wifi/mode {"mode":"hotspot"}, from the network
\* (wifi_store_switch_mode): the password, the reply carrying it, the mode
StaToHotspot ==
    /\ Act /\ pc = "sta" /\ staCreds \in GoodPairs
    /\ draws < MaxPw
    /\ hq' = <<W("hp", draws + 1), W("pending", TRUE)>>
    /\ after' = "reply"
    /\ replyPw' = draws + 1 /\ draws' = draws + 1
    /\ holdFrom' = <<>> /\ forgot' = FALSE
    /\ UNCHANGED <<nvs, pc, mq, mafter, ap, panel, newPw, staCreds, losses,
                   known, entered>>

\* config_apply.c: a new network, joined before it is saved
StaChangeCreds(p) ==
    /\ Act /\ pc = "sta" /\ staCreds \in GoodPairs /\ p # staCreds
    /\ hq' = SaveCreds(p)
    /\ staCreds' = p
    /\ entered' = entered \cup {p}
    /\ holdFrom' = <<>> /\ forgot' = FALSE
    /\ UNCHANGED <<nvs, pc, after, mq, mafter, ap, panel, newPw, replyPw, draws,
                   losses, known>>

\* POST /api/wifi/mode {"mode":"sta",...}, from a phone on the hotspot
HotspotToSta(p) ==
    /\ Act /\ pc = "hotspot" /\ ap \in known
    /\ hq' = SaveCreds(p)
    /\ after' = "replySta"
    /\ entered' = entered \cup {p}
    /\ holdFrom' = <<>> /\ forgot' = FALSE
    /\ UNCHANGED <<nvs, pc, mq, mafter, ap, panel, newPw, replyPw, staCreds,
                   draws, losses, known>>

\* Wake key held (button_task runs on STA and hotspot boots): wifi_store_forget
Hold ==
    /\ ~waitRelease
    /\ Act /\ pc \in {"sta", "hotspot"}
    /\ hq' = Forget /\ after' = "forgot" /\ pc' = "busy"
    /\ holdFrom' = Boots(nvs) /\ forgot' = FALSE
    /\ UNCHANGED <<nvs, mq, mafter, ap, panel, newPw, replyPw, staCreds,
                   draws, losses, known, entered>>

Release ==
    /\ waitRelease /\ pc \in {"sta", "hotspot"}
    /\ waitRelease' = FALSE
    /\ UNCHANGED frame

FrameAction ==
    \/ Step \/ MStep \/ Continue \/ SetupPoll \/ SetupRestart
    \/ Sleep \/ PowerLoss
    \/ \E p \in GoodPairs : SetupSaveSta(p) \/ StaChangeCreds(p) \/ HotspotToSta(p)
    \/ SetupSaveHotspot \/ StaToHotspot \/ Hold

Next == Boot \/ Release \/ (FrameAction /\ UNCHANGED waitRelease)

Spec == Init /\ [][Next]_vars

----------------------------------------------------------------------------
(* Properties *)

\* The setup screen's QR joins the setup AP
SetupJoinable == pc = "setup" => panel = QR("setup", ap)

\* The owner can join the hotspot: the phone has its password, or the panel
\* shows it
HotspotJoinable == pc = "hotspot" => (ap \in known \/ panel = QR("hotspot", ap))

\* A station joins with a pair the owner gave, never half of one and half of
\* another
StaCredsEntered == pc = "sta" => staCreds \in entered

\* A hold inherited at boot cannot enqueue Forget. Release preserves
\* credentials, and a fresh owner hold is then enabled in either mode.
WakeReleaseGate ==
    /\ waitRelease => after # "forgot"
    /\ (pc \in {"sta", "hotspot"} /\ Idle /\ acts < MaxActs) =>
        IF waitRelease THEN (ENABLED Release /\ ~ENABLED Hold) ELSE ENABLED Hold

\* Holding the wake key opens setup; one cut short by power loss leaves the
\* frame as it was
HoldOpensSetup ==
    pc \in {"sta", "hotspot"} =>
        /\ ~forgot
        /\ holdFrom = <<>> \/ Boots(nvs) = holdFrom

=============================================================================
