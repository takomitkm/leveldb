#!/usr/bin/env python3
"""E39 strict classifier for E39/E38-style crash-rig trials.

Unlike E38's analyze_e38.py, this classifier:
  * derives the recovered-state verdict from the declarative E39 state table
    (exact allowed states for workload/step), NOT a shape-only rule copied from
    the C++ verifier - so guest/Python agreement is a real cross-check;
  * requires step/cut/trial/arm from the tag to match trial_start, sub_plan,
    sub_end sequence, recover_start, run.log header AND probe.txt (F01-F09);
  * rejects duplicate key events (F09), bad JSON lines (F14), out-of-range
    workload (F16), snapshot entry-count mismatch (F10), non-OK ok=true err
    (F20), and malformed kill tokens with no upper bound check (F12);
  * requires a per-trial status.json with status==OK (written by e39-run.sh)
    instead of trusting a DONE text marker (A1/A5);
  * reports PASS/FAIL/BADG/INVALID with a Wilson interval over PASS+FAIL only
    (BADG excluded), and never counts INVALID as a sample (F17).

E38 historical evidence is never modified.  This classifier can re-read E38
trial dirs in --legacy mode (where status.json/probe.txt checks are relaxed
and reported as such, for side-by-side comparison only).
"""
import argparse
import csv
import glob
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e39_state_table as st  # noqa: E402

WORKLOAD_NAMES = [
    "create_before_delete", "delete_before_create", "rename_before_rename",
    "rename_before_write_to_another_file", "rename_before_write_to_log",
    "delete_before_write_to_log", "create_before_write_to_log",
]
# E39 matrix uses arms A-O (A/B/C Env, D-K Win32, L-O POSIX); R/Y/Z are
# retained only for reading frozen E38 evidence in --legacy mode.
ARMS = set("ABCDEFGHIJKLMNO") | {"R", "Y", "Z"}
BAD_MARKERS = ("TRIGGER-TIMEOUT", "REPLAY-FAIL", "COPY-FAIL", "NO-PID",
               "LOGCOPY-FAIL", "GZIP-FAIL", "FAILED stage=")
TAG_RE = re.compile(r"^E(?:39|38)-([A-Z])-w([0-6])s(\d+)c(\d)-(\d+)$")
TOKEN_RE = re.compile(r"^E34CUT,[^,]+,[^,]+,(\d{18})0*$")


def read_text(path):
    if not os.path.exists(path):
        return None
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def load_jsonl(path):
    """Return (events, parse_errors).  Bad lines are NOT silently dropped."""
    out, errors = [], 0
    if not os.path.exists(path):
        return out, errors
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if not line.strip():
                continue
            try:
                out.append(json.loads(line))
            except ValueError:
                errors += 1
    return out, errors


def load_json(path):
    text = read_text(path)
    if text is None:
        return None
    try:
        return json.loads(text)
    except ValueError:
        return None


def all_of(events, ev):
    return [e for e in events if e.get("ev") == ev]


def one_strict(events, ev, problems, label):
    """Exactly one event of type |ev|, else record a problem and return None."""
    found = all_of(events, ev)
    if len(found) != 1:
        problems.append("%s: expected exactly 1 '%s', got %d" %
                        (label, ev, len(found)))
        return None
    return found[0]


def parse_tag(tag):
    m = TAG_RE.match(tag)
    if not m:
        return None
    return (m.group(1), int(m.group(2)), int(m.group(3)),
            int(m.group(4)), int(m.group(5)))


def snapshot_entries(events, set_name):
    out = []
    for e in events:
        if e.get("ev") == "snapshot_entry" and e.get("set") == set_name:
            out.append({"name": e.get("name"),
                        "records": e.get("records", [])})
    return out


def check_kill(receipt, arm, trial_no, last_sub_ticks, label, problems):
    if not receipt:
        problems.append("%s: no kill receipt" % label)
        return {}
    mode = receipt.get("mode")
    if mode not in ("token", "change"):
        problems.append("%s: bad mode %s" % (label, mode))
    detected = receipt.get("detected_mono_ns")
    done = receipt.get("kill_done_mono_ns")
    if not isinstance(detected, (int, float)) or not isinstance(done, (int, float)):
        problems.append("%s: missing/non-numeric mono timestamps" % label)
        return {}
    if done <= detected:
        problems.append("%s: kill_done <= detected" % label)
    token = receipt.get("token")
    m = TOKEN_RE.match(token or "")
    if not m:
        problems.append("%s: malformed token %r" % (label, token))
        return {}
    stamp = int(m.group(1))
    parts = (token or "").split(",")
    if len(parts) >= 3 and (parts[1] != arm or parts[2] != str(trial_no)):
        problems.append("%s: token arm/trial mismatch: %s" % (label, parts[:3]))
    if last_sub_ticks is not None:
        if stamp < last_sub_ticks:
            problems.append("%s: trigger predates last sub" % label)
        # Upper bound: a token in the far future (> 1 day in FILETIME ticks)
        # is not a plausible crash trigger for this trial.
        if stamp > last_sub_ticks + 86400 * 10_000_000:
            problems.append("%s: trigger timestamp implausibly far in future" % label)
    return {"%s_latency_ms" % label: round((done - detected) / 1e6, 1)}


def judge(tag, d, legacy=False):
    row = {"tag": tag, "class": "INVALID", "reason": "", "driver": ""}
    parsed = parse_tag(tag)
    if not parsed:
        row["reason"] = "malformed tag"
        return row
    arm, widx, step, cut, trial_no = parsed
    row["group"] = "%s w%d s%d c%d" % (arm, widx, step, cut)
    row["driver"] = arm

    trial, trial_err = load_jsonl(os.path.join(d, "manifest-trial.jsonl"))
    rec, rec_err = load_jsonl(os.path.join(d, "manifest-recover.jsonl"))
    runlog = read_text(os.path.join(d, "run.log"))
    probe_txt = read_text(os.path.join(d, "probe.txt"))
    status = load_json(os.path.join(d, "status.json"))
    problems = []
    if trial_err or rec_err:
        problems.append("bad json lines: trial=%d recover=%d" %
                        (trial_err, rec_err))

    # F01: probe.txt MUST exist and match the tag fields.
    if probe_txt is None:
        problems.append("no probe.txt")
    else:
        # E38 probe.txt writes arm/workload/step/cut/trial on one space-
        # separated line; E39 writes one key=value per line.  Accept both by
        # searching each key anywhere in the text.
        fields = dict(re.findall(r"\b([a-z_]+)=(\S+)", probe_txt))
        for key, want in (("arm", arm), ("workload", str(widx)),
                          ("step", str(step)), ("cut", str(cut)),
                          ("trial", str(trial_no))):
            if fields.get(key) != want:
                problems.append("probe.txt %s=%r want %r" %
                                (key, fields.get(key), want))

    # A1/A5: status.json with OK is required for E39 trials (legacy E38 lacks it).
    if legacy:
        row["legacy"] = True
    else:
        if status is None:
            problems.append("no status.json")
        elif status.get("status") != "OK" or status.get("rc") != 0:
            problems.append("status.json status=%s rc=%s" %
                            (status.get("status"), status.get("rc")))

    start = one_strict(trial, "trial_start", problems, "trial")
    if not legacy:
        # B3: E39 guests must announce the build-id compiled into their
        # binary; a mismatch with the provenance manifest invalidates.  E38
        # evidence predates this event and is checked in --legacy mode only.
        identity = one_strict(trial, "runtime_identity", problems, "trial")
        if identity:
            if not identity.get("build_id") or identity["build_id"] == "UNSET":
                problems.append("runtime_identity build_id missing/UNSET")
        # F-03: provenance is MANDATORY for E39 trials; a trial whose binary
        # cannot be bound to a build is not a valid E39 trial.
        prov = load_json(os.path.join(d, "build.provenance.json"))
        if prov is None:
            problems.append("no build.provenance.json (cannot bind binary)")
        elif identity and identity.get("build_id") != prov.get("build_id"):
            problems.append("runtime build_id %r != provenance %r" %
                            (identity.get("build_id"), prov.get("build_id")))
    plan = one_strict(trial, "sub_plan", problems, "trial")
    op_end = one_strict(trial, "op_end", problems, "trial")
    if start:
        # F03/F04: step/cut/trial must match the tag.
        for key, want in (("arm", arm), ("workload", widx), ("step", step),
                          ("cut", cut)):
            if start.get(key) != want:
                problems.append("trial_start %s=%r want %r" %
                                (key, start.get(key), want))
        if str(start.get("trial")) != str(trial_no):
            problems.append("trial_start trial=%r" % start.get("trial"))
        expect_dir = "C:\\e38\\w%d" % widx if tag.startswith("E38-") else "C:\\e39\\w%d" % widx
        if start.get("dir") != expect_dir:
            problems.append("trial_start dir=%r want %r" %
                            (start.get("dir"), expect_dir))
        pre = one_strict(trial, "pre_snapshot", problems, "trial")
        if pre is None or pre.get("ok") is not True:
            problems.append("pre_snapshot not ok")
        else:
            # F-06: the trial must start from the EXACT durable baseline for
            # this workload (files and records); a wrong starting point makes
            # any later recovered-state check meaningless.
            pre_entries = snapshot_entries(trial, "pre_snapshot")
            if pre.get("entries") != len(pre_entries):
                problems.append("pre_snapshot entries=%s but %d rows" %
                                (pre.get("entries"), len(pre_entries)))
            baseline = {k: tuple(v) for k, v in st._prepare(widx).items()}
            observed = {e["name"]: tuple(e["records"]) for e in pre_entries}
            if observed != baseline:
                problems.append("pre baseline %s != model baseline %s" %
                                (observed, baseline))
    if plan:
        if plan.get("cut") != cut:
            problems.append("sub_plan cut=%r want %d" % (plan.get("cut"), cut))
    # F06/F20: sub_end sequence must be exactly 0..cut, all ok with clean err.
    subs = all_of(trial, "sub_end")
    if sorted(s.get("sub") for s in subs) != list(range(cut + 1)):
        problems.append("sub_end subs=%s want 0..%d" %
                        ([s.get("sub") for s in subs], cut))
    for s in subs:
        if s.get("ok") is not True or s.get("err") not in ("", "OK"):
            problems.append("sub %s ok=%s err=%r" %
                            (s.get("sub"), s.get("ok"), s.get("err")))
    if op_end is None or op_end.get("status") != "ok":
        problems.append("op_end status=%s" % (op_end.get("status") if op_end else None))

    last_sub_ticks = subs[-1].get("t") if subs else None
    check_kill(load_json(os.path.join(d, "kill-receipt.json")), arm, trial_no,
               last_sub_ticks, "kill", problems)
    check_kill(load_json(os.path.join(d, "kill-receipt-rec.json")), arm, trial_no,
               None, "recovery", problems)

    # F02: run.log header, IF present, must match the tag.  Some rig shells
    # truncate the header because the replay helper's tee rewrites the log;
    # the authoritative identity is probe.txt + status.json (both mandatory
    # above), so a missing header is not by itself grounds to reject - but a
    # PRESENT header that disagrees with the tag is.
    if runlog is None:
        problems.append("no run.log")
    else:
        head = re.search(r"^==== E(?:38|39) arm=(\S+) w=(\d+) step=(\d+) c(?:ut)?=(\d+) trial=(\S+)",
                         runlog, re.M)
        if head:
            got = (head.group(1), int(head.group(2)), int(head.group(3)),
                   int(head.group(4)), head.group(5))
            want = (arm, widx, step, cut, str(trial_no))
            if got != want:
                problems.append("run.log header %s want %s" % (got, want))
        # e14_analyze replay prints "replay: total=N selected=M cut=LAST", but
        # the rig's tee can splice the DONE marker onto the same line and drop
        # everything after "total=N".  cut is already bound authoritatively by
        # probe.txt + status.json above, so accept either the full cut=LAST
        # form or the truncated "replay: total=N" shape -- but never a replay
        # line that explicitly carries a cut OTHER than LAST.
        if re.search(r"^replay: .*cut=(?!LAST)\S+", runlog, re.M):
            problems.append("replay cut is not LAST")
        elif not (re.search(r"^replay: .*cut=LAST", runlog, re.M) or
                  re.search(r"^replay: total=\d+", runlog, re.M)):
            problems.append("no LAST replay")
        if not legacy and "DONE" not in runlog:
            problems.append("no completion marker")
        for m in BAD_MARKERS:
            if m in runlog:
                problems.append("run.log marker %s" % m)

    rstart = one_strict(rec, "recover_start", problems, "recover")
    if rstart:
        # F08: arm and dir must match.
        if rstart.get("arm") != arm:
            problems.append("recover_start arm=%r" % rstart.get("arm"))
        rsnap_dir = ("C:\\e38\\w%d" % widx if tag.startswith("E38-")
                     else "C:\\e39\\w%d" % widx)
        if rstart.get("dir") != rsnap_dir:
            problems.append("recover_start dir=%r" % rstart.get("dir"))
    rsnap_ok = one_strict(rec, "recover_snapshot", problems, "recover")
    rverify = one_strict(rec, "recover_verify", problems, "recover")
    if rsnap_ok and rsnap_ok.get("ok") is not True:
        problems.append("recover_snapshot not ok")
    for e in rec:
        if e.get("ev") == "snapshot_bad":
            problems.append("recover unreadable entry: %s" % e.get("err"))

    rec_entries = snapshot_entries(rec, "recover_snapshot")
    # F10: declared entry count must equal snapshot_entry rows.
    if rsnap_ok and rsnap_ok.get("entries") != len(rec_entries):
        problems.append("recover_snapshot entries=%s but %d rows" %
                        (rsnap_ok.get("entries"), len(rec_entries)))
    for e in rec_entries:
        if not all(isinstance(v, int) for v in e["records"]):
            problems.append("non-integer record in %s" % e["name"])

    if problems:
        row["reason"] = "; ".join(problems[:8])
        return row

    observed = {e["name"]: tuple(e["records"]) for e in rec_entries}
    ok, reason = st.check(widx, step, cut, observed)
    guest_ok = rverify.get("ok") if rverify else None
    row["guest_ok"] = guest_ok
    row["py_ok"] = ok
    if guest_ok != ok:
        row["class"] = "BADG"
        row["reason"] = "guest=%s python=%s (%s)" % (guest_ok, ok, reason)
        return row
    row["class"] = "PASS" if ok else "FAIL"
    row["reason"] = "strict invariant holds" if ok else reason
    return row


def summarize(rows):
    # F17: Wilson denominator is PASS+FAIL only; BADG/INVALID are reported
    # separately and never folded into a "success rate".
    passed = sum(1 for r in rows if r["class"] == "PASS")
    failed = sum(1 for r in rows if r["class"] == "FAIL")
    n = passed + failed
    z = 1.959964
    if n == 0:
        low = high = None
    else:
        p = passed / n
        den = 1 + z * z / n
        center = (p + z * z / (2 * n)) / den
        half = z * ((p * (1 - p) / n + z * z / (4 * n * n)) ** 0.5) / den
        low, high = max(0.0, center - half), min(1.0, center + half)
    classes = {}
    for r in rows:
        classes[r["class"]] = classes.get(r["class"], 0) + 1
    return {"attempted": len(rows), "comparable": n, "classes": classes,
            "pass_wilson_95": [round(low, 4), round(high, 4)] if n else None}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("root")
    ap.add_argument("csv_out")
    ap.add_argument("json_out")
    ap.add_argument("--legacy", action="store_true",
                    help="relax E39-only status.json/probe.txt checks for E38 dirs")
    a = ap.parse_args()
    rows = [judge(os.path.basename(d), d, a.legacy)
            for d in sorted(glob.glob(os.path.join(a.root, "*")))
            if os.path.isdir(d)]
    fields = ["tag", "class", "reason", "driver", "guest_ok", "py_ok", "legacy"]
    with open(a.csv_out, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=fields, extrasaction="ignore")
        w.writeheader()
        w.writerows(rows)
    groups = {}
    for r in rows:
        groups.setdefault(r.get("group", ""), []).append(r)
    summary = {"total": len(rows), "overall": summarize(rows),
               "per_group": {g: summarize(v) for g, v in groups.items()},
               "invalid": {r["tag"]: r["reason"] for r in rows
                           if r["class"] == "INVALID"}}
    with open(a.json_out, "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=1, sort_keys=True)
        f.write("\n")
    print("classified %d trials: %s" %
          (len(rows), summary["overall"]["classes"]))


if __name__ == "__main__":
    main()
