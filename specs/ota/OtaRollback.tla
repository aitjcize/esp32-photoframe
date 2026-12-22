---------------------------- MODULE OtaRollback ---------------------------
(* The legacy key holds release tags or, on a boot after older firmware,
   the latest Dev failure. The dedicated key may hold an earlier hash.
   OtaUpdate covers the crash decision itself for a single release. *)
Hashes == {"old", "new"}
Images == Hashes \cup {"tag"}
VARIABLES legacy, dev, phase, expectedDev, expectedTag
vars == <<legacy, dev, phase, expectedDev, expectedTag>>

Init ==
    /\ legacy \in Images \cup {""}
    /\ dev \in Hashes \cup {""}
    /\ expectedDev = IF legacy \in Hashes THEN legacy ELSE dev
    /\ expectedTag = (legacy = "tag")
    /\ phase = "boot"

\* Copy the most recent failure first. A reset can interrupt either write.
Boot ==
    /\ phase = "boot"
    /\ IF legacy \in Hashes
       THEN /\ dev' = legacy /\ phase' = "copied"
       ELSE /\ UNCHANGED dev /\ phase' = "ready"
    /\ UNCHANGED <<legacy, expectedDev, expectedTag>>

Erase ==
    /\ phase = "copied"
    /\ legacy' = "" /\ phase' = "ready"
    /\ UNCHANGED <<dev, expectedDev, expectedTag>>

Reset ==
    /\ phase' = "boot"
    /\ UNCHANGED <<legacy, dev, expectedDev, expectedTag>>

\* Both channels can serve the same tag. A Dev hash never evicts that tag.
Record(image) ==
    /\ phase = "ready"
    /\ IF image = "tag"
       THEN /\ legacy' = image /\ expectedTag' = TRUE
            /\ UNCHANGED <<dev, expectedDev>>
       ELSE /\ dev' = image /\ expectedDev' = image
            /\ UNCHANGED <<legacy, expectedTag>>
    /\ phase' = "boot"

Next == Boot \/ Erase \/ Reset \/ (\E image \in Images : Record(image))
Spec == Init /\ [][Next]_vars

LastDevSurvives == (IF legacy \in Hashes THEN legacy ELSE dev) = expectedDev
TagSurvives == (legacy = "tag") = expectedTag
Blocked(image) == IF image \in Hashes THEN image = dev ELSE image = legacy
NoFailedOffer ==
    phase = "ready" =>
        \A channel \in {"stable", "dev"} :
            \A image \in (IF channel = "stable" THEN {"tag"} ELSE Images) :
                Blocked(image) = (IF image = "tag" THEN expectedTag ELSE image = expectedDev)
=============================================================================
