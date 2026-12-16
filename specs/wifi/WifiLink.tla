------------------------------ MODULE WifiLink ------------------------------
(* The station link's reconnect logic (main/wifi_manager.c with
   main/wifi_retry_policy.c) and its callers in main/main.c: the boot's
   bounded connect, then either keep_reconnecting and late_wifi_task (a frame
   that stays awake) or stop_connecting (a scheduled wake), and the network
   change in main/config_apply.c. The tasks interleave: the event handler,
   the rejected-retry timer, the caller and late_wifi_task; s_policy_lock
   makes each locked region one step. The driver and the access point are
   abstract: an attempt joins, is rejected or finds no AP, and a link drops
   when the AP goes. *)
EXTENDS Naturals, Sequences

CONSTANTS
    Interactive,    \* the boot stays awake (else a scheduled wake)
    NewNet,         \* the network config_apply.c tries: "none", "up", "reject" or "down"
    MaxRetry,       \* WIFI_MAX_RETRY
    MinRejects,     \* WIFI_MIN_REJECTS
    MaxApChanges

APStates == {"up", "reject", "down"}

VARIABLES
    radio,      \* "off", "idle", "connecting", "linked" (associated), "online" (has an IP)
    net,        \* the network the station is configured for: "home" or "new"
    events,     \* the event loop's queue
    ap,         \* [home, new] -> what the AP does with our credentials
    apChanges,
    \* wifi_retry_state_t
    stopped, unbounded, attempts, rejects, verdict,
    connBit, failBit, isConn,   \* WIFI_CONNECTED_BIT, WIFI_FAIL_BIT, s_is_connected
    timer,      \* the rejected-retry timer: "idle" or "armed"
    hpc,        \* event handler: "idle", or "discTail" (after the locked part)
    mpc,        \* the caller (app_main, then config_apply)
    result,     \* what wifi_manager_connect returned
    lpc,        \* late_wifi_task
    onlineWork  \* startup_online_work ran

vars == <<radio, net, events, ap, apChanges, stopped, unbounded, attempts, rejects,
          verdict, connBit, failBit, isConn, timer, hpc, mpc, result, lpc, onlineWork>>
retry == <<stopped, unbounded, attempts, rejects, verdict>>

Init ==
    /\ radio = "off" /\ net = "home" /\ events = <<>>
    /\ \E h \in APStates : ap = [home |-> h, new |-> IF NewNet = "none" THEN "down" ELSE NewNet]
    /\ apChanges = 0
    /\ stopped = FALSE /\ unbounded = FALSE /\ attempts = 0 /\ rejects = 0
    /\ verdict = "reconnect"
    /\ connBit = FALSE /\ failBit = FALSE /\ isConn = FALSE
    /\ timer = "idle" /\ hpc = "idle"
    /\ mpc = "reset" /\ result = "none" /\ lpc = "none" /\ onlineWork = FALSE

Ev(e, r) == [e |-> e, r |-> r]

\* esp_wifi_connect: one attempt, if the station is started and idle
Connect(r) == r' = IF r = "idle" THEN "connecting" ELSE r

----------------------------------------------------------------------------
(* The driver and the AP *)

Attempt ==
    /\ radio = "connecting"
    /\ CASE ap[net] = "up" -> radio' = "linked" /\ events' = Append(events, Ev("connected", "-"))
         [] ap[net] = "reject" -> radio' = "idle" /\ events' = Append(events, Ev("disc", "auth"))
         [] OTHER -> radio' = "idle" /\ events' = Append(events, Ev("disc", "noap"))
    /\ UNCHANGED <<net, ap, apChanges, retry, connBit, failBit, isConn, timer, hpc, mpc,
                   result, lpc, onlineWork>>

Dhcp ==
    /\ radio = "linked" /\ ap[net] = "up"
    /\ radio' = "online"
    /\ events' = Append(events, Ev("gotip", "-"))
    /\ UNCHANGED <<net, ap, apChanges, retry, connBit, failBit, isConn, timer, hpc, mpc,
                   result, lpc, onlineWork>>

LinkDrop ==
    /\ radio \in {"linked", "online"} /\ ap[net] # "up"
    /\ radio' = "idle"
    /\ events' = Append(events, Ev("disc", "other"))
    /\ UNCHANGED <<net, ap, apChanges, retry, connBit, failBit, isConn, timer, hpc, mpc,
                   result, lpc, onlineWork>>

ApChange ==
    /\ apChanges < MaxApChanges
    /\ \E s \in APStates \ {ap.home} : ap' = [ap EXCEPT !.home = s]
    /\ apChanges' = apChanges + 1
    /\ UNCHANGED <<radio, net, events, retry, connBit, failBit, isConn, timer, hpc, mpc,
                   result, lpc, onlineWork>>

----------------------------------------------------------------------------
(* event_handler *)

\* wifi_retry_on_disconnect
Decide(r) ==
    LET rj == IF r = "auth" THEN rejects + 1
              ELSE IF r = "noap" THEN rejects ELSE 0
        v == IF stopped THEN "stopped"
             ELSE IF rj > MaxRetry THEN "rejected"
             ELSE IF ~unbounded /\ attempts >= MaxRetry
                  THEN IF rj >= MinRejects THEN "rejected" ELSE "unreachable"
             ELSE "reconnect"
    IN [rejects |-> rj, verdict |-> v,
        \* past MaxRetry the count changes nothing (unbounded), so it stops there
        attempts |-> IF v = "reconnect" /\ attempts < MaxRetry THEN attempts + 1 ELSE attempts]

Handle ==
    /\ hpc = "idle" /\ events # <<>>
    /\ LET ev == Head(events) IN
       /\ events' = Tail(events)
       /\ CASE ev.e = "start" ->
                 /\ Connect(radio)
                 /\ UNCHANGED <<retry, connBit, failBit, isConn, timer, hpc>>
            [] ev.e = "connected" ->
                 /\ attempts' = 0 /\ rejects' = 0
                 /\ UNCHANGED <<radio, stopped, unbounded, verdict, connBit, failBit, isConn,
                                timer, hpc>>
            [] ev.e = "gotip" ->
                 /\ isConn' = TRUE /\ connBit' = TRUE
                 /\ UNCHANGED <<radio, retry, failBit, timer, hpc>>
            [] OTHER ->  \* disc: the locked part
                 LET d == Decide(ev.r) IN
                 /\ rejects' = d.rejects /\ attempts' = d.attempts /\ verdict' = d.verdict
                 /\ IF d.verdict = "reconnect" THEN Connect(radio) ELSE radio' = radio
                 /\ failBit' = (failBit \/ d.verdict \in {"rejected", "unreachable"})
                 /\ timer' = IF d.verdict = "rejected" /\ unbounded THEN "armed" ELSE timer
                 /\ hpc' = "discTail"
                 /\ UNCHANGED <<stopped, unbounded, connBit, isConn>>
    /\ UNCHANGED <<net, ap, apChanges, mpc, result, lpc, onlineWork>>

\* The disconnect's unlocked tail
DiscTail ==
    /\ hpc = "discTail"
    /\ isConn' = FALSE /\ connBit' = FALSE /\ hpc' = "idle"
    /\ UNCHANGED <<radio, net, events, ap, apChanges, retry, failBit, timer, mpc, result,
                   lpc, onlineWork>>

\* rejected_retry_cb (wifi_retry_resume)
TimerFires ==
    /\ timer = "armed"
    /\ timer' = "idle"
    /\ IF verdict = "rejected"
       THEN /\ attempts' = 0 /\ rejects' = 0 /\ verdict' = "reconnect"
            /\ failBit' = FALSE
            /\ Connect(radio)
       ELSE UNCHANGED <<attempts, rejects, verdict, failBit, radio>>
    /\ UNCHANGED <<net, events, ap, apChanges, stopped, unbounded, connBit, isConn, hpc, mpc,
                   result, lpc, onlineWork>>

----------------------------------------------------------------------------
(* The caller: wifi_manager_connect, then what main.c and config_apply.c do *)

\* mpc steps of wifi_manager_connect(n): "reset", "stopRadio", "start", "wait"
Main ==
    \/ /\ mpc = "stopRadio"   \* esp_wifi_stop; an association it ends is reported
       /\ radio' = "off"
       /\ \/ events' = events
          \/ radio \in {"connecting", "linked", "online"} /\ events' = Append(events, Ev("disc", "other"))
       /\ mpc' = "start"
       /\ UNCHANGED <<net, retry, connBit, failBit, isConn, timer, result, lpc, onlineWork>>
    \/ /\ mpc = "start"  \* esp_wifi_set_config, esp_wifi_start
       /\ radio' = "idle"
       /\ events' = Append(events, Ev("start", "-"))
       /\ mpc' = "wait"
       /\ UNCHANGED <<net, retry, connBit, failBit, isConn, timer, result, lpc, onlineWork>>
    \/ /\ mpc = "reset"  \* wifi_retry_reset, clear both bits
       /\ stopped' = FALSE /\ attempts' = 0 /\ rejects' = 0 /\ verdict' = "reconnect"
       /\ connBit' = FALSE /\ failBit' = FALSE
       /\ mpc' = "stopRadio"
       /\ UNCHANGED <<radio, net, events, unbounded, isConn, timer, result, lpc, onlineWork>>
    \/ /\ mpc = "wait"   \* a bit, or WIFI_CONNECT_TIMEOUT_MS
       /\ IF connBit /\ radio \notin {"linked", "online"}
          THEN \* the bit of the link before (wifi_retry_joined): wait on
               /\ connBit' = FALSE
               /\ UNCHANGED <<result, mpc>>
          ELSE /\ result' = IF connBit THEN "ok"
                             ELSE IF failBit /\ verdict = "rejected" THEN "rejected"
                             ELSE "timeout"
               /\ mpc' = "connected"
               /\ UNCHANGED connBit
       /\ UNCHANGED <<radio, net, events, retry, failBit, isConn, timer, lpc, onlineWork>>
    /\ UNCHANGED <<ap, apChanges, hpc>>

\* What the boot does with the result
AfterBoot ==
    /\ mpc = "connected" /\ net = "home" /\ lpc = "none"
    /\ IF Interactive
       THEN \* wifi_manager_keep_reconnecting, then the online work or late_wifi_task
            /\ unbounded' = TRUE
            /\ IF verdict = "unreachable"
               THEN /\ verdict' = "reconnect" /\ attempts' = 0 /\ failBit' = FALSE
                    /\ Connect(radio)
                    /\ UNCHANGED timer
               ELSE /\ timer' = IF verdict = "rejected" THEN "armed" ELSE timer
                    /\ UNCHANGED <<verdict, attempts, failBit, radio>>
            /\ IF result = "ok"
               THEN onlineWork' = TRUE /\ lpc' = "skip"
               ELSE lpc' = "wait" /\ UNCHANGED onlineWork
            /\ mpc' = "up"
            /\ UNCHANGED <<stopped, rejects>>
       ELSE IF result = "ok"
       THEN /\ mpc' = "up" /\ lpc' = "skip"
            /\ UNCHANGED <<radio, retry, failBit, timer, onlineWork>>
       ELSE \* wifi_manager_stop_connecting
            /\ stopped' = TRUE /\ verdict' = "stopped" /\ timer' = "idle"
            /\ radio' = "off"
            /\ mpc' = "asleep" /\ lpc' = "skip"
            /\ UNCHANGED <<unbounded, attempts, rejects, failBit, onlineWork>>
    /\ UNCHANGED <<net, events, ap, apChanges, connBit, isConn, hpc, result>>

\* config_apply.c on a frame that is up: join NewNet; back to home if that fails
ChangeNet ==
    /\ Interactive /\ NewNet # "none"
    /\ mpc = "up" /\ net = "home" /\ onlineWork
    /\ net' = "new" /\ mpc' = "reset"
    /\ UNCHANGED <<radio, events, ap, apChanges, retry, connBit, failBit, isConn, timer,
                   hpc, result, lpc, onlineWork>>

AfterChange ==
    /\ mpc = "connected" /\ net = "new"
    /\ IF result = "ok"
       THEN mpc' = "done" /\ UNCHANGED net
       ELSE net' = "home" /\ mpc' = "reset"   \* reconnect to the old network
    /\ UNCHANGED <<radio, events, ap, apChanges, retry, connBit, failBit, isConn, timer,
                   hpc, result, lpc, onlineWork>>

AfterRevert ==
    /\ mpc = "connected" /\ net = "home" /\ lpc # "none"
    /\ mpc' = "done"
    /\ UNCHANGED <<radio, net, events, ap, apChanges, retry, connBit, failBit, isConn,
                   timer, hpc, result, lpc, onlineWork>>

\* late_wifi_task
Late ==
    /\ lpc = "wait"
    /\ connBit \/ failBit
    /\ IF failBit /\ ~isConn THEN failBit' = FALSE ELSE UNCHANGED failBit
    /\ IF isConn THEN lpc' = "done" /\ onlineWork' = TRUE
       ELSE UNCHANGED <<lpc, onlineWork>>
    /\ UNCHANGED <<radio, net, events, ap, apChanges, retry, connBit, isConn, timer, hpc,
                   mpc, result>>

Next ==
    \/ Attempt \/ Dhcp \/ LinkDrop \/ ApChange
    \/ Handle \/ DiscTail \/ TimerFires
    \/ Main \/ AfterBoot \/ ChangeNet \/ AfterChange \/ AfterRevert \/ Late

Spec ==
    /\ Init /\ [][Next]_vars
    /\ WF_vars(Attempt) /\ WF_vars(Dhcp) /\ WF_vars(LinkDrop)
    /\ WF_vars(Handle) /\ WF_vars(DiscTail) /\ WF_vars(TimerFires)
    /\ WF_vars(Main) /\ WF_vars(AfterBoot) /\ WF_vars(AfterChange) /\ WF_vars(AfterRevert)
    /\ WF_vars(Late)

----------------------------------------------------------------------------
(* Properties *)

HomeUp == ap.home = "up"

\* A frame that stays awake comes online once its AP takes it, and runs the
\* online work (time sync, Home Assistant, the update check)
AwakeComesOnline ==
    Interactive => (<>[]HomeUp => <>[](isConn /\ net = "home") \/ <>[](net = "new" /\ isConn))

OnlineWorkRuns == Interactive => (<>[]HomeUp => <>onlineWork)

\* A scheduled wake that gave up leaves the radio off
GaveUpOff == mpc = "asleep" => radio = "off"

=============================================================================
