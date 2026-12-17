---------------------------- MODULE CurrentImage ----------------------------
(* The current-image files and the panel: what /api/current_image serves
   (display_flow_open_current) and what display_manager_show_last draws again
   (a hotspot session's restore), after uploads (display_received_image in
   main/http_server.c, with main/display_flow.c), album rotation, a clear, and
   power lost at any file operation or during a refresh, and the boot after
   it (display_flow_clean_at_boot). Uploads run in the
   HTTP task and rotation in its own, sharing the display mutex. A file holds
   a picture, named by a number; a thumbnail holds the number of the picture
   it shows. *)
EXTENDS Naturals, Sequences

CONSTANTS
    MaxUploads,
    MaxRotations,
    MaxLosses,
    Restores,       \* whether a hotspot session puts the last picture back
    Kinds           \* upload formats: subset of {"bmp", "png", "jpg"}

Albums == {"alb1", "alb2"}
AlbumThumb == [a \in Albums |-> a \o "_t"]
Paths == {"tmp", "thumb_tmp", "cur_bmp", "cur_png", "cur_jpg", "cur_src", "cur_epd"}
         \cup Albums \cup {AlbumThumb[a] : a \in Albums}
Torn == 999    \* a refresh cut short: the panel shows neither picture

VARIABLES
    files,     \* path -> picture (0: no file)
    link,      \* .current.lnk: a path, or "" when absent
    panel,     \* the picture on the panel (0: blank)
    lock,      \* display mutex holder: "", "U", "R"
    uq, rq,    \* the upload task's and the rotation task's remaining steps
    ureg, rreg,\* picture a task has read and is drawing
    uploads, rotations, losses,
    booted     \* the last step was a power loss and the boot after it

vars == <<files, link, panel, lock, uq, rq, ureg, rreg, uploads, rotations, losses, booted>>

Init ==
    /\ files = [p \in Paths |-> CASE p = "alb1" \/ p = "alb1_t" -> 101
                                  [] p = "alb2" \/ p = "alb2_t" -> 102
                                  [] OTHER -> 0]
    /\ link = "alb1" /\ panel = 101
    /\ lock = ""
    /\ uq = <<>> /\ rq = <<>> /\ ureg = 0 /\ rreg = 0
    /\ uploads = 0 /\ rotations = 0 /\ losses = 0
    /\ booted = FALSE

Op(o, p) == [o |-> o, p |-> p]
Ops(o, ps) == [i \in 1..Len(ps) |-> Op(o, ps[i])]
If(c, s) == IF c THEN s ELSE <<>>

----------------------------------------------------------------------------
(* The C's steps *)

\* display_manager_show_image(p): read under the mutex, refresh, link
ShowFile(p) == <<Op("lock", ""), Op("read", p), Op("refresh", ""), Op("shown", ""),
                 Op("link", p), Op("unlock", "")>>
\* image_processor_*_to_display then end_rgb_stream publishing name
Stream(src, name) == <<Op("lock", ""), Op("read", src), Op("refresh", ""), Op("shown", ""),
                       Op("link", name), Op("unlock", "")>>

\* display_flow_drop_stale_current(keep, keep_thumbnail), persistent storage
DropStale(keep, thumb) ==
    Ops("unlink", SelectSeq(<<"cur_png", "cur_bmp", "cur_epd">>, LAMBDA p : p # keep))
    \o If(~thumb, <<Op("unlink", "cur_jpg")>>) \o <<Op("unlink", "cur_src")>>

\* display_flow_retire_source(tmp, format, fresh_thumbnail), persistent storage
Retire(kind, thumb) ==
    <<Op("unlink", "cur_src")>> \o
    (IF kind = "jpg"
     THEN <<Op("unlink", "cur_png")>> \o If(~thumb, <<Op("unlink", "cur_jpg")>>)
          \o <<Op("rename", <<"tmp", "cur_src">>)>>
     ELSE <<Op("unlink", "cur_png"), Op("rename", <<"tmp", "cur_png">>)>>
          \o If(~thumb, <<Op("unlink", "cur_jpg")>>))
    \o <<Op("unlink", "cur_bmp"), Op("unlink", "cur_epd")>>

PromoteThumb == <<Op("unlink", "cur_jpg"), Op("rename", <<"thumb_tmp", "cur_jpg">>)>>

\* display_received_image
UploadSteps(kind, thumb) ==
    IF kind = "bmp"
    THEN <<Op("unlink", "cur_bmp"), Op("rename", <<"tmp", "cur_bmp">>)>>
         \o ShowFile("cur_bmp") \o If(thumb, PromoteThumb) \o DropStale("cur_bmp", thumb)
    ELSE Stream("tmp", IF kind = "jpg" THEN "cur_jpg" ELSE "cur_png")
         \o Retire(kind, thumb) \o If(thumb, PromoteThumb)

\* display_manager_show_last, from the link it read before taking the mutex
Replayable(p) == p \in {"cur_bmp", "cur_epd"} \cup Albums
ShowLastSteps(l) ==
    IF Replayable(l) THEN <<Op("read", l), Op("refresh", ""), Op("shown", ""), Op("link", l),
                            Op("unlock", "")>>
    ELSE IF l = "cur_png" THEN <<Op("read", "cur_png"), Op("refresh", ""), Op("shown", ""),
                                 Op("link", l), Op("unlock", "")>>
    ELSE IF l = "cur_jpg" THEN <<Op("read", "cur_src"), Op("refresh", ""), Op("shown", ""),
                                 Op("link", l), Op("unlock", "")>>
    ELSE <<Op("unlock", "")>>

----------------------------------------------------------------------------

\* One step of task t (queue q, register r)
Exec(t, q, r) ==
    LET op == Head(q) IN
    /\ CASE op.o = "lock" ->
              /\ lock = "" /\ lock' = t
              /\ UNCHANGED <<files, link, panel, r>>
         [] op.o = "unlock" ->
              /\ lock' = "" /\ UNCHANGED <<files, link, panel, r>>
         [] op.o = "unlink" ->
              /\ files' = [files EXCEPT ![op.p] = 0]
              /\ UNCHANGED <<link, panel, lock, r>>
         [] op.o = "rename" ->  \* a missing source fails and changes nothing
              /\ files' = IF files[op.p[1]] = 0 THEN files
                          ELSE [files EXCEPT ![op.p[2]] = files[op.p[1]], ![op.p[1]] = 0]
              /\ UNCHANGED <<link, panel, lock, r>>
         [] op.o = "read" ->
              /\ r' = files[op.p] /\ UNCHANGED <<files, link, panel, lock>>
         [] op.o = "refresh" ->
              /\ panel' = Torn /\ UNCHANGED <<files, link, lock, r>>
         [] op.o = "shown" ->
              /\ panel' = r /\ UNCHANGED <<files, link, lock, r>>
         [] op.o = "link" ->
              /\ link' = op.p /\ UNCHANGED <<files, panel, lock, r>>
         [] op.o = "restore" ->
              /\ UNCHANGED <<files, link, panel, lock, r>>

\* A read of a missing file fails the display: the task stops there (the C's
\* error paths unlink what they staged; not modeled)
UStep ==
    /\ uq # <<>>
    /\ IF Head(uq).o = "read" /\ files[Head(uq).p] = 0
       THEN /\ uq' = <<>> /\ lock' = "" /\ UNCHANGED <<files, link, panel, ureg>>
       ELSE IF Head(uq).o = "restore"
       THEN /\ uq' = <<Op("lock", "")>> \o ShowLastSteps(link)
            /\ UNCHANGED <<files, link, panel, lock, ureg>>
       ELSE /\ Exec("U", uq, ureg) /\ uq' = Tail(uq)
            /\ UNCHANGED rreg \* (Exec leaves r as ureg)
    /\ booted' = FALSE
    /\ UNCHANGED <<rq, rreg, uploads, rotations, losses>>

RStep ==
    /\ rq # <<>>
    /\ IF Head(rq).o = "read" /\ files[Head(rq).p] = 0
       THEN /\ rq' = <<>> /\ lock' = "" /\ UNCHANGED <<files, link, panel, rreg>>
       ELSE IF Head(rq).o = "restore"
       THEN /\ rq' = <<Op("lock", "")>> \o ShowLastSteps(link)
            /\ UNCHANGED <<files, link, panel, lock, rreg>>
       ELSE /\ Exec("R", rq, rreg) /\ rq' = Tail(rq)
    /\ booted' = FALSE
    /\ UNCHANGED <<uq, ureg, uploads, rotations, losses>>

\* POST /api/display_image: the body and thumbnail land in their temp files
Upload ==
    /\ uq = <<>> /\ uploads < MaxUploads
    /\ \E kind \in Kinds, thumb \in BOOLEAN :
         /\ files' = [files EXCEPT !["tmp"] = uploads + 1,
                                   !["thumb_tmp"] = IF thumb THEN uploads + 1 ELSE @]
         /\ uq' = UploadSteps(kind, thumb)
    /\ uploads' = uploads + 1
    /\ booted' = FALSE
    /\ UNCHANGED <<link, panel, lock, rq, ureg, rreg, rotations, losses>>

\* The rotation task: an album picture, or (a hotspot session ending) the
\* last picture again
Rotate ==
    /\ rq = <<>> /\ rotations < MaxRotations
    /\ \/ \E a \in Albums : rq' = ShowFile(a)
       \/ Restores /\ rq' = <<Op("restore", "")>>
    /\ rotations' = rotations + 1
    /\ booted' = FALSE
    /\ UNCHANGED <<files, link, panel, lock, uq, ureg, rreg, uploads, losses>>

\* What the link needs: its file, and a JPEG's original kept beside .current.jpg
Needed(l) == {l} \cup (IF l = "cur_jpg" THEN {"cur_src"} ELSE {})
Leftovers == {"tmp", "thumb_tmp", "cur_png", "cur_bmp", "cur_epd", "cur_src"}

\* display_flow_clean_at_boot, before any task runs: removes the temp files and
\* the full-size originals the link doesn't need (unlinks: a loss during it
\* only leaves the next boot more to do)
BootClean(f, l) == [p \in Paths |-> IF p \in Leftovers \ Needed(l) THEN 0 ELSE f[p]]

PowerLoss ==
    /\ losses < MaxLosses
    /\ uq # <<>> \/ rq # <<>>
    /\ uq' = <<>> /\ rq' = <<>> /\ lock' = ""
    /\ losses' = losses + 1
    /\ files' = BootClean(files, link)
    /\ booted' = TRUE
    /\ UNCHANGED <<link, panel, ureg, rreg, uploads, rotations>>

Next == UStep \/ RStep \/ Upload \/ Rotate \/ PowerLoss

Spec == Init /\ [][Next]_vars

----------------------------------------------------------------------------
(* Properties, checked whenever no display is in progress *)

Rest == uq = <<>> /\ rq = <<>> /\ panel # Torn

Thumb(p) == IF p \in Albums THEN AlbumThumb[p] ELSE "cur_jpg"

\* display_flow_open_current
Served ==
    IF link = "" THEN 0
    ELSE IF files[Thumb(link)] # 0 THEN files[Thumb(link)]
    ELSE IF link = "cur_jpg" THEN files["cur_src"]
    ELSE IF link \in Albums \cup {"cur_epd"} THEN 0
    ELSE files[link]

\* What display_manager_show_last draws
Redrawn ==
    IF Replayable(link) \/ link = "cur_png" THEN files[link]
    ELSE IF link = "cur_jpg" THEN files["cur_src"]
    ELSE 0

\* /api/current_image shows the panel's picture, or nothing
ServesThePanel == Rest => Served \in {0, panel}

\* Putting the picture back draws the panel's picture, or nothing (rotation)
RedrawsThePanel == Rest => Redrawn \in {0, panel}

\* After a boot nothing is left that no display will use: a download, an
\* upload or an original the link doesn't need (each can fill a small storage)
NoLeftoversAfterBoot == booted => \A p \in Leftovers \ Needed(link) : files[p] = 0

\* The boot cleanup removes nothing /api/current_image serves or a restore draws
BootKeepsTheCurrentImage == [][PowerLoss => Served' = Served /\ Redrawn' = Redrawn]_vars

=============================================================================
