--------------------------- MODULE OtaPolicyTable ---------------------------
(* Prints OtaPolicy's answer for every input in a small domain, one line per
   row, for host_tests/fixtures/ota_policy_table.txt (make tla-table) *)
EXTENDS OtaPolicy, Naturals, Sequences, TLC

Slots == {0, 1}
Versions == 1..2
Stored == 0..2  \* 0: not stored
Crashes == {0, 1, 2, 3, 254, 255}

S(x) == ToString(x)

ASSUME \A r \in Slots, cur \in Versions, f \in Slots, fv \in Stored, tv \in Stored,
          inv \in BOOLEAN, ran \in BOOLEAN, crash \in BOOLEAN, n \in Crashes :
    LET d == TrialDecide(r, cur, f, fv, tv, inv, ran, crash, n)
    IN PrintT("trial " \o S(r) \o " " \o S(cur) \o " " \o S(f) \o " " \o S(fv) \o " "
              \o S(tv) \o " " \o S(inv) \o " " \o S(ran) \o " " \o S(crash) \o " " \o S(n) \o " "
              \o d.act \o " " \o S(d.crashes))

ASSUME \A auto \in BOOLEAN, cur \in 1..3, latest \in 1..3, on \in BOOLEAN, rb \in 0..3 :
    PrintT("auto " \o S(auto) \o " " \o S(cur) \o " " \o S(latest) \o " " \o S(on) \o " "
           \o S(rb) \o " " \o S(ShouldAutoInstall(auto, cur, latest, on, rb)))

ASSUME \A cur \in 1..3, rb \in 1..3 :
    PrintT("stale " \o S(cur) \o " " \o S(rb) \o " " \o S(RolledBackIsStale(cur, rb)))

\* The two release versions and two unrelated Dev hashes.
ASSUME \A dev \in BOOLEAN, cur \in 1..4, next \in 1..4, blocked \in BOOLEAN :
    LET cd == cur > 2
        nd == next > 2
    IN PrintT("channel " \o S(dev) \o " " \o S(cur) \o " " \o S(next) \o " " \o S(blocked)
              \o " " \o S(Offers(dev, cd, nd, cur, next))
              \o " " \o S(ChannelInstall(dev, cd, nd, TRUE, cur, next, TRUE, blocked))
              \o " " \o S(CanForget(cd, nd, cur, next)))

ASSUME \A shown \in Stored, ver \in Stored, requested \in Stored, ch \in Versions :
    PrintT("target " \o S(shown) \o " " \o S(ver) \o " " \o S(requested) \o " " \o S(ch)
           \o " " \o S(TargetMatches(shown, ver, requested, ch, 1, 2)))

ASSUME \A shown \in Stored, ver \in Stored, captured \in Stored, ch \in Versions :
    PrintT("ha " \o S(shown) \o " " \o S(ver) \o " " \o S(captured) \o " " \o S(ch)
           \o " " \o S(HAInstall(shown, ver, ch, captured, 1, 2)))

\* TLC wants a behavior to check; there is none
VARIABLE done
Init == done = TRUE
Next == UNCHANGED done

=============================================================================
