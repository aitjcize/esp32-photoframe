----------------------------- MODULE OtaChannel ----------------------------
(* One distinct image per channel. A browser retains its displayed offer,
   while a delayed HA request expires on any channel change. Failed tags
   and hashes are remembered independently across resets. *)
Channels == {"stable", "dev"}
Other(c) == IF c = "stable" THEN "dev" ELSE "stable"
VARIABLES channel, cache, phase, offer, pending, checked, installed, shown, queued, failed
vars == <<channel, cache, phase, offer, pending, checked, installed, shown, queued, failed>>

Init ==
    /\ channel = "stable" /\ cache = {}
    /\ phase = "idle" /\ offer = "" /\ pending = FALSE
    /\ checked = FALSE /\ installed = ""
    /\ shown = "" /\ queued = "" /\ failed = {}

\* reserve() prevents a switch while checking or installing.
Check ==
    /\ phase = "idle"
    /\ phase' = "checking" /\ offer' = "" /\ pending' = FALSE
    /\ UNCHANGED <<channel, cache, checked, installed, shown, queued, failed>>

Result ==
    /\ phase = "checking"
    /\ phase' = "idle" /\ offer' = channel /\ pending' \in BOOLEAN
    /\ (pending' => channel \notin failed)
    /\ checked' = TRUE /\ cache' = cache \cup {channel}
    /\ UNCHANGED <<channel, installed, shown, queued, failed>>

\* Under the mutex, clear the destination's cached latest version, then
\* persist the new channel. A reset can interrupt either side of the switch.
Clear ==
    /\ phase = "idle" /\ phase' = "switching"
    /\ cache' = cache \ {Other(channel)}
    /\ UNCHANGED <<channel, offer, pending, checked, installed, shown, queued, failed>>

Switch ==
    /\ phase = "switching"
    /\ channel' = Other(channel) /\ phase' = "idle"
    /\ offer' = "" /\ pending' = FALSE /\ checked' = FALSE
    /\ queued' = IF queued = "" THEN "" ELSE "expired"
    /\ UNCHANGED <<cache, installed, shown, failed>>

Show ==
    /\ phase = "idle" /\ offer # ""
    /\ shown' = offer
    /\ UNCHANGED <<channel, cache, phase, offer, pending, checked, installed, queued, failed>>

Queue ==
    /\ phase = "idle" /\ queued = ""
    /\ queued' = channel
    /\ UNCHANGED <<channel, cache, phase, offer, pending, checked, installed, shown, failed>>

Install ==
    /\ phase = "idle" /\ offer # ""
    /\ \/ pending /\ installed' = offer
       \/ shown = channel /\ installed' = shown
       \/ queued = channel /\ installed' = queued
    /\ phase' = "installing" /\ pending' = FALSE
    /\ UNCHANGED <<channel, cache, offer, checked, shown, queued, failed>>

Reset ==
    /\ phase' = "idle" /\ offer' = "" /\ pending' = FALSE /\ installed' = ""
    /\ queued' = ""
    /\ failed' \in {failed, IF installed = "" THEN failed ELSE failed \cup {installed}}
    /\ UNCHANGED <<channel, cache, checked, shown>>

Next == Check \/ Result \/ Clear \/ Switch \/ Show \/ Queue \/ Install \/ Reset
Spec == Init /\ [][Next]_vars

NoStaleCache == channel \in cache => checked
NoStaleInstall == (installed # "" => installed = channel /\ checked)
                  /\ (pending => offer = channel /\ checked /\ offer \notin failed)
                  /\ (queued \in Channels => queued = channel)
=============================================================================
