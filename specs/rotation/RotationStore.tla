---------------------------- MODULE RotationStore ----------------------------
(* What NVS holds for the rotation schedules (#180), the pinned certificates
   and the image ETag, across power loss between any two writes, and a
   rollback to firmware before schedules and the return from it
   (main/config_manager.c: schedules_persist, pins_save_locked,
   config_manager_set_image_etag, the boot in config_manager_init with
   load_schedules, adopt_legacy_pin and drop_unused_pins,
   config_manager_note_reset_boot; main/config_apply.c for a save; the fetch
   in main/utils.c).

   Two schedules, each fetching from a server with a self-signed certificate
   (all the servers here are). A certificate is named by its server; an ETag
   by the server whose picture it is. Writes run in two queues, as in the C:
   the config task's and the fetch task's, interleaved. *)
EXTENDS Naturals, Sequences, FiniteSets

CONSTANTS
    Servers,
    MaxOps,         \* operations started (saves, trusts, fetches, draws)
    MaxResets,      \* power losses
    MaxRollbacks,   \* rollbacks to firmware before schedules (each returns)
    PinReadFails,   \* whether ca_pins may fail to read at a boot
    PinWriteFails   \* whether storing ca_pins may fail (NVS full)

None == "-"
NoTag == <<None, None>>          \* no ETag: <<url's server, picture>>
Other == "S"                     \* a picture not from a URL (storage, upload)
Sched == 1..2
NoRot == <<None, None>>          \* rot_mirsum absent

VARIABLES
    nvs,       \* the keys, each written whole
    fw,        \* "new" or "old": what runs
    mrot,      \* the new firmware's schedules in memory: <<server, server>>
    mpins,     \* its pins: server -> the certificate held, or None
    unread,    \* ca_pins was stored but didn't read at this boot
    mmir,      \* what ca_cert holds as this firmware knows it: <<server, cert>>
    mstale,    \* ca_cert and ca_cert_srv disagreed at boot (a write cut short)
    mdrop,     \* an older firmware's dropped pin, found while ca_pins didn't read
    mtag,      \* its ETag
    panel,     \* the picture on the panel
    cq, fq,    \* the config and fetch tasks' remaining steps
    want,      \* the servers the owner trusts (a pin wanted while used)
    bad,       \* a 304 kept a picture other than the one asked for
    ops, resets, rollbacks

vars == <<nvs, fw, mrot, mpins, unread, mmir, mstale, mdrop, mtag, panel, cq, fq, want,
          bad, ops, resets, rollbacks>>

NoPins == [s \in Servers |-> None]
PinsOf(S) == [s \in Servers |-> IF s \in S THEN s ELSE None]
Used(r) == {r[i] : i \in Sched}

Init ==
    /\ nvs = [rot |-> <<"A", "B">>, mir |-> NoRot, lurl |-> "A",
              pins |-> PinsOf({"A", "B"}), ca |-> "A", casrv |-> "A",
              casum |-> "A", etag |-> NoTag, imgetag |-> None]
    /\ fw = "new"
    /\ mrot = <<"A", "B">> /\ mpins = PinsOf({"A", "B"}) /\ unread = FALSE
    /\ mmir = <<"A", "A">> /\ mstale = FALSE /\ mdrop = None
    /\ mtag = NoTag /\ panel = Other
    /\ cq = <<>> /\ fq = <<>>
    /\ want = {"A", "B"} /\ bad = FALSE
    /\ ops = 0 /\ resets = 0 /\ rollbacks = 0

W(k, v) == [op |-> "w", k |-> k, v |-> v]
Draw(p) == [op |-> "draw", k |-> "", v |-> p]
Mem(t) == [op |-> "mtag", k |-> "", v |-> t]
\* The owner's trust holds once the pin it took is stored (a ghost step)
Trusted(S) == [op |-> "want", k |-> "", v |-> S]

----------------------------------------------------------------------------
(* The C's writes *)

\* What ca_cert should hold for these pins: the first schedule's server's pin
Mirror(p, first) == IF p[first] # None THEN <<first, p[first]>> ELSE <<None, None>>

\* ca_cert when it changes: ca_cert_srv, ca_cert, ca_cert_sum erased in that
\* order, and the new one written sum, certificate, server (mirror_save_locked)
MirrorW(p, first, m, stale) ==
    IF ~stale /\ m = Mirror(p, first) THEN <<>>
    ELSE <<W("casrv", None), W("ca", None), W("casum", None)>> \o
         IF p[first] # None
         THEN <<W("casum", p[first]), W("ca", p[first]), W("casrv", first)>>
         ELSE <<>>

\* pins_save_locked: nothing while ca_pins didn't read; the pins before
\* ca_cert when they hold what ca_cert had of an older firmware's (pinsFirst),
\* after it otherwise
PinsSave(p, first, m, stale, unr, pinsFirst) ==
    IF unr THEN <<>>
    ELSE IF pinsFirst THEN <<W("pins", p)>> \o MirrorW(p, first, m, stale)
    ELSE MirrorW(p, first, m, stale) \o <<W("pins", p)>>

\* schedules_persist: rot_mirsum (the checksum of the schedules it writes),
\* rot_scheds, the older keys (image_url and the ETag mirror among them),
\* rot_mirsum erased
Persist(r, t) ==
    <<W("mir", r), W("rot", r), W("lurl", r[1]),
      W("imgetag", IF t[1] = r[1] THEN t[2] ELSE None), W("mir", NoRot)>>

\* config_manager_set_image_etag: etag_url, then image_etag's mirror
EtagSet(t, first) ==
    <<W("etag", t), W("imgetag", IF t[1] = first /\ t # NoTag THEN t[2] ELSE None)>>

----------------------------------------------------------------------------
(* The new firmware's operations; a config one waits for the last *)

NewIdle == fw = "new" /\ cq = <<>>

\* A save of schedules r (config_apply.c apply_rotate_schedules): each new
\* server pinned (pins saved), the schedules stored, unused pins dropped
Save(r) ==
    /\ NewIdle /\ ops < MaxOps /\ r # mrot
    /\ LET added == {s \in Used(r) : mpins[s] = None}
           p1 == [s \in Servers |-> IF s \in added THEN s ELSE mpins[s]]
           pinW == IF added = {} THEN <<>>
                   ELSE PinsSave(p1, mrot[1], mmir, mstale, unread, FALSE) \o <<Trusted(added)>>
           m1 == IF added = {} \/ unread THEN mmir ELSE Mirror(p1, mrot[1])
           s1 == IF added = {} \/ unread THEN mstale ELSE FALSE
           p2 == [s \in Servers |-> IF s \in Used(r) THEN p1[s] ELSE None]
           \* drop_unused_pins: saves when pins went or ca_cert should change
           dropping == p2 # p1 \/ m1[1] # Mirror(p2, r[1])[1] \/ s1
           dropW == IF dropping THEN PinsSave(p2, r[1], m1, s1, unread, FALSE) ELSE <<>>
       IN \* a new pin over pins that didn't read is refused
          /\ (unread => added = {})
          /\ cq' = pinW \o Persist(r, mtag) \o dropW
          /\ mrot' = r /\ mpins' = p2
          /\ mmir' = IF dropping /\ ~unread THEN Mirror(p2, r[1]) ELSE m1
          /\ mstale' = IF dropping /\ ~unread THEN FALSE ELSE s1
    /\ ops' = ops + 1
    /\ UNCHANGED <<nvs, fw, unread, mdrop, mtag, panel, fq, want, bad, resets, rollbacks>>

\* A save whose new pin can't be stored: ca_cert already rewritten for it
\* (mirror_save_locked goes first), the change refused, and the snapshot of
\* the pins put back and stored (config_manager_pins_settle); the schedules
\* aren't stored
SaveFails(r) ==
    /\ PinWriteFails /\ NewIdle /\ ops < MaxOps /\ r # mrot /\ ~unread
    /\ LET added == {s \in Used(r) : mpins[s] = None}
           p1 == [s \in Servers |-> IF s \in added THEN s ELSE mpins[s]]
           m1 == Mirror(p1, mrot[1])
       IN /\ added # {}
          /\ cq' = MirrorW(p1, mrot[1], mmir, mstale)
                   \o PinsSave(mpins, mrot[1], m1, FALSE, FALSE, FALSE)
          /\ mmir' = Mirror(mpins, mrot[1]) /\ mstale' = FALSE
    /\ ops' = ops + 1
    /\ UNCHANGED <<nvs, fw, mrot, mpins, unread, mdrop, mtag, panel, fq, want, bad, resets,
                   rollbacks>>

\* Trust certificate for schedule i's server: pinned afresh
Trust(i) ==
    /\ NewIdle /\ ops < MaxOps /\ ~unread
    /\ LET s == mrot[i]
           p == [mpins EXCEPT ![s] = s]
           w == PinsSave(p, mrot[1], mmir, mstale, unread, FALSE)
       IN /\ cq' = w \o <<Trusted({s})>>
          /\ mpins' = p
          /\ mmir' = Mirror(p, mrot[1]) /\ mstale' = FALSE
    /\ ops' = ops + 1
    /\ UNCHANGED <<nvs, fw, mrot, unread, mdrop, mtag, panel, fq, want, bad, resets, rollbacks>>

\* The same when the pin can't be stored: ca_cert rewritten, then put back
\* with the pins as they were, the trust refused
TrustFails(i) ==
    /\ PinWriteFails /\ NewIdle /\ ops < MaxOps /\ ~unread
    /\ LET p == [mpins EXCEPT ![mrot[i]] = mrot[i]]
       IN /\ cq' = MirrorW(p, mrot[1], mmir, mstale)
                   \o MirrorW(mpins, mrot[1], Mirror(p, mrot[1]), TRUE)
          /\ mmir' = Mirror(mpins, mrot[1]) /\ mstale' = FALSE
    /\ ops' = ops + 1
    /\ UNCHANGED <<nvs, fw, mrot, mpins, unread, mdrop, mtag, panel, fq, want, bad, resets,
                   rollbacks>>

\* A pin change first reads ca_pins again when it didn't at boot
Reread ==
    /\ NewIdle /\ unread
    /\ LET merged == [s \in Servers |-> IF mpins[s] # None THEN mpins[s] ELSE nvs.pins[s]]
           p == IF mdrop # None THEN [merged EXCEPT ![mdrop] = None] ELSE merged
       IN /\ mpins' = p /\ unread' = FALSE /\ mdrop' = None
          \* what the boot took from ca_cert is stored, and ca_cert rewritten
          /\ cq' = PinsSave(p, mrot[1], mmir, mstale, FALSE, TRUE)
          /\ mmir' = Mirror(p, mrot[1]) /\ mstale' = FALSE
    /\ UNCHANGED <<nvs, fw, mrot, mtag, panel, fq, want, bad, ops, resets, rollbacks>>

\* A rotation fetching schedule i's URL: If-None-Match with the ETag held
\* for it; a 304 keeps the panel, otherwise the picture is drawn and its
\* ETag stored
Fetch(i) ==
    /\ fw = "new" /\ fq = <<>> /\ ops < MaxOps
    /\ LET s == mrot[i]
           notModified == mtag[1] = s /\ mtag[2] = s
       IN IF notModified
          THEN /\ bad' = (bad \/ panel # s)
               /\ fq' = <<>>
          ELSE /\ fq' = <<Draw(s), Mem(<<s, s>>)>> \o EtagSet(<<s, s>>, mrot[1])
               /\ UNCHANGED bad
    /\ ops' = ops + 1
    /\ UNCHANGED <<nvs, fw, mrot, mpins, unread, mmir, mstale, mdrop, mtag, panel, cq, want, resets, rollbacks>>

\* Anything else drawn (storage, an upload): the ETag is forgotten
DrawOther ==
    /\ fw = "new" /\ fq = <<>> /\ ops < MaxOps
    /\ fq' = <<Draw(Other), Mem(NoTag)>> \o EtagSet(NoTag, mrot[1])
    /\ ops' = ops + 1
    /\ UNCHANGED <<nvs, fw, mrot, mpins, unread, mmir, mstale, mdrop, mtag, panel, cq, want, bad, resets, rollbacks>>

\* A queued step of either task
Do(q) == IF q[1].op = "w" THEN nvs' = [nvs EXCEPT ![q[1].k] = q[1].v] ELSE UNCHANGED nvs
StepPanel(q) == IF q[1].op = "draw" THEN panel' = q[1].v ELSE UNCHANGED panel
StepTag(q) == IF q[1].op = "mtag" THEN mtag' = q[1].v ELSE UNCHANGED mtag

ConfigStep ==
    /\ cq # <<>>
    /\ Do(cq) /\ cq' = Tail(cq)
    /\ want' = IF cq[1].op = "want" THEN want \cup cq[1].v ELSE want
    /\ UNCHANGED <<fw, mrot, mpins, unread, mmir, mstale, mdrop, mtag, panel, fq, bad, ops, resets, rollbacks>>

FetchStep ==
    /\ fq # <<>>
    /\ Do(fq) /\ StepPanel(fq) /\ StepTag(fq) /\ fq' = Tail(fq)
    /\ UNCHANGED <<fw, mrot, mpins, unread, mmir, mstale, mdrop, cq, want, bad, ops, resets, rollbacks>>

----------------------------------------------------------------------------
(* The new firmware's boot, from what NVS holds (config_manager_init, then
   config_manager_note_reset_boot): it takes what an older firmware changed,
   and queues its own writes *)

BootNew(readable) ==
    LET n == nvs
        have == n.pins # NoPins /\ readable
        unr == n.pins # NoPins /\ ~readable
        p0 == IF have THEN n.pins ELSE NoPins
        \* load_schedules / legacy_apply: an older firmware's image_url goes
        \* to every schedule
        \* rot_mirsum matching the stored schedules: the older keys lag them;
        \* not matching, the save stopped before them, and the keys hold
        \* what they did (an older firmware's edits among them)
        pending == n.mir = n.rot
        urlChanged == ~pending /\ n.lurl # n.rot[1]
        r == IF urlChanged THEN <<n.lurl, n.lurl>> ELSE n.rot
        schedW == IF pending \/ urlChanged THEN Persist(r, NoTag)
                  ELSE IF n.mir # NoRot THEN <<W("mir", NoRot)>> ELSE <<>>
        \* The ETag: image_etag other than its mirror is an older firmware's,
        \* forgotten; then note_reset_boot forgets any (this is a reset boot)
        tagW == IF n.etag # NoTag \/ n.imgetag # None THEN EtagSet(NoTag, r[1]) ELSE <<>>
        \* What ca_cert holds, as the boot reads it
        m0 == IF n.ca # None THEN <<n.casrv, n.ca>> ELSE <<None, None>>
        s0 == (n.ca # None) # (n.casrv # None)
        \* adopt_legacy_pin
        replaced == n.ca # None /\ n.casum # n.ca
        erased == n.ca = None
        \* ca_cert matching its checksum is this firmware's copy, ca_cert_srv's
        \* (nobody's when that's gone: a write cut short); otherwise the
        \* older firmware's, for its image URL
        server == IF replaced THEN n.lurl ELSE n.casrv
        p1 == CASE unr -> IF n.ca # None /\ server # None THEN [p0 EXCEPT ![server] = n.ca] ELSE p0
                [] ~have -> IF n.ca # None /\ server # None THEN [p0 EXCEPT ![server] = n.ca] ELSE p0
                [] replaced -> [p0 EXCEPT ![n.lurl] = n.ca]
                [] erased /\ n.casrv # None -> [p0 EXCEPT ![n.lurl] = None]
                [] OTHER -> p0
        adopting == ~unr /\ p1 # p0
        adoptW == IF adopting THEN PinsSave(p1, r[1], m0, s0, unr, TRUE) ELSE <<>>
        m1 == IF adopting THEN Mirror(p1, r[1]) ELSE m0
        s1 == IF adopting THEN FALSE ELSE s0
        \* drop_unused_pins, not over pins that didn't read
        p2 == IF unr THEN p1 ELSE [s \in Servers |-> IF s \in Used(r) THEN p1[s] ELSE None]
        dropping == ~unr /\ (p2 # p1 \/ m1[1] # Mirror(p2, r[1])[1] \/ s1)
        dropW == IF dropping THEN PinsSave(p2, r[1], m1, s1, unr, FALSE) ELSE <<>>
    IN /\ fw' = "new"
       /\ mrot' = r /\ mpins' = p2 /\ unread' = unr /\ mtag' = NoTag
       /\ mmir' = IF dropping THEN Mirror(p2, r[1]) ELSE m1
       /\ mstale' = IF dropping THEN FALSE ELSE s1
       /\ mdrop' = IF unr /\ n.ca = None /\ n.casrv # None THEN n.lurl ELSE None
       /\ cq' = schedW \o tagW \o adoptW \o dropW
       /\ fq' = <<>>

----------------------------------------------------------------------------
(* Power loss and the older firmware *)

\* Power loss, at any write of this firmware's (the older firmware's own
\* writes are taken whole: what it leaves half-done is its own; README)
Reset ==
    /\ resets < MaxResets
    /\ fw = "new" \/ cq = <<>>
    /\ resets' = resets + 1
    /\ IF fw = "new"
       THEN \E ok \in IF PinReadFails THEN BOOLEAN ELSE {TRUE} : BootNew(ok)
       ELSE /\ cq' = <<>> /\ fq' = <<>>
            /\ UNCHANGED <<fw, mrot, mpins, unread, mmir, mstale, mdrop, mtag>>
    /\ UNCHANGED <<nvs, panel, want, bad, ops, rollbacks>>

Rollback ==
    /\ NewIdle /\ fq = <<>> /\ rollbacks < MaxRollbacks
    /\ fw' = "old" /\ rollbacks' = rollbacks + 1
    /\ UNCHANGED <<nvs, mrot, mpins, unread, mmir, mstale, mdrop, mtag, panel, cq, fq, want, bad, ops, resets>>

Return ==
    /\ fw = "old" /\ cq = <<>> /\ fq = <<>>
    /\ \E ok \in IF PinReadFails THEN BOOLEAN ELSE {TRUE} : BootNew(ok)
    /\ UNCHANGED <<nvs, panel, want, bad, ops, resets, rollbacks>>

OldIdle == fw = "old" /\ cq = <<>> /\ ops < MaxOps

\* Firmware before schedules: image_url and the one ca_cert. It fetches its
\* URL (storing image_etag), moves to another self-signed server (pinning
\* it), drops its pin once a public CA verifies its server, or draws
\* something else
OldFetch ==
    /\ OldIdle
    /\ cq' = <<Draw(nvs.lurl), W("imgetag", nvs.lurl)>>
    /\ ops' = ops + 1
    /\ UNCHANGED <<nvs, fw, mrot, mpins, unread, mmir, mstale, mdrop, mtag, panel, fq, want, bad, resets, rollbacks>>

OldMove(s) ==
    /\ OldIdle /\ s # nvs.lurl
    /\ cq' = <<W("lurl", s), W("ca", s)>>
    /\ want' = want \cup {s}
    /\ ops' = ops + 1
    /\ UNCHANGED <<nvs, fw, mrot, mpins, unread, mmir, mstale, mdrop, mtag, panel, fq, bad, resets, rollbacks>>

OldUnpin ==
    /\ OldIdle /\ nvs.ca # None
    /\ cq' = <<W("ca", None)>>
    /\ want' = want \ {nvs.lurl}
    /\ ops' = ops + 1
    /\ UNCHANGED <<nvs, fw, mrot, mpins, unread, mmir, mstale, mdrop, mtag, panel, fq, bad, resets, rollbacks>>

OldDrawOther ==
    /\ OldIdle
    /\ cq' = <<Draw(Other)>>
    /\ ops' = ops + 1
    /\ UNCHANGED <<nvs, fw, mrot, mpins, unread, mmir, mstale, mdrop, mtag, panel, fq, want, bad, resets, rollbacks>>

\* The older firmware's steps run in the config queue; it draws too
OldStep ==
    /\ fw = "old" /\ cq # <<>>
    /\ Do(cq) /\ StepPanel(cq) /\ cq' = Tail(cq)
    /\ UNCHANGED <<fw, mrot, mpins, unread, mmir, mstale, mdrop, mtag, fq, want, bad, ops, resets, rollbacks>>

Next ==
    \/ \E r \in Servers \X Servers : Save(r) \/ SaveFails(r)
    \/ \E i \in Sched : Trust(i) \/ TrustFails(i) \/ Fetch(i)
    \/ DrawOther \/ Reread
    \/ fw = "new" /\ ConfigStep
    \/ FetchStep
    \/ Reset \/ Rollback \/ Return
    \/ OldFetch \/ \E s \in Servers : OldMove(s)
    \/ OldUnpin \/ OldDrawOther \/ OldStep

Spec == Init /\ [][Next]_vars

----------------------------------------------------------------------------
(* Checked *)

\* Every server a schedule uses and the owner trusts has its own certificate
\* pinned, once the new firmware has finished writing
PinsKept ==
    (fw = "new" /\ cq = <<>> /\ ~unread) =>
        \A i \in Sched : mrot[i] \in want => mpins[mrot[i]] = mrot[i]

\* A 304 only ever keeps the picture it was asked for
NoWrong304 == ~bad

=============================================================================
