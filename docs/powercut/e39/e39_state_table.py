#!/usr/bin/env python3
"""E39 reference state table for the seven fs-order workloads.

This is a DECLARATIVE, INDEPENDENT implementation of the per-(workload, step,
cut) allowed-state model.  It is the specification that the revised C++
Verify() and the revised analyze classifier are both checked against, but it
does not reuse either of their rule sets: it re-simulates the sub-operation
sequences from the workload definitions in util/fs_order_workload.cc.

A state is {file_name: tuple(record_values)}.  A trailing partial (<8-byte)
record is ignored by every reader (util/fs_order_leveldb_env.cc), so states
only ever contain complete records.

Crash model for a cut at sub-operation k: the probe runs subs [0..k] and the
host kills QEMU after sub k returned.  A sub that returned may still have had
its effect lost if it performed no durable flush, and an earlier sub's effect
may be lost too.  The allowed-state set is therefore the set of logical states
after every prefix sub 0..k (plus the state before the step, i.e. "nothing in
this step became visible").  This is strictly narrower than E38's shape-only
verifiers: wrong names, wrong record values, stray files and step-shape
confusion are all rejected.
"""
from typing import Dict, List, Tuple

State = Dict[str, Tuple[int, ...]]


def _prepare(widx: int) -> State:
    if widx == 0:
        return {"0": ()}
    if widx == 1:
        return {"0": ()}
    if widx == 2:
        return {"0": (), "1": ()}
    if widx == 3:
        return {"0": (2,), "1": (1,)}
    if widx == 4:
        return {"0": (1,), "1": ()}
    if widx == 5:
        return {"0": (0,)}
    if widx == 6:
        return {"0": (1,), "1": ()}
    raise ValueError("workload %d" % widx)


def _subs(widx: int, step: int) -> List[str]:
    """Named sub-operation sequence for step, mirroring BeginStep in C++."""
    s = step
    if widx == 0:
        return ["create:%d" % (s + 1), "sync-file", "sync-dir", "close",
                "delete:%d" % s]
    if widx == 1:
        return ["delete:%d" % s, "sync-dir", "create:%d" % (s + 1),
                "sync-file", "close"]
    if widx == 2:
        return ["rename:%d:%d" % (s, s + 2), "sync-dir"]
    if widx == 3:
        return ["rename:%d:%d" % (s, s + 2), "sync-dir", "open:%d" % (s + 1),
                "append:%d:%d" % (s + 1, s + 3), "sync", "close"]
    if widx == 4:
        return ["rename:%d:%d" % (s + 1, s + 2), "sync-dir", "open:0",
                "append:0:%d" % (s + 2), "sync", "close"]
    if widx == 5:
        return ["create:%d" % (s + 1), "sync", "close", "delete:%d" % (s + 1),
                "sync-dir", "open:0", "append:0:%d" % (s + 1), "sync", "close"]
    if widx == 6:
        return ["delete:%d" % (s + 1), "create:%d" % (s + 2), "sync", "close",
                "sync-dir", "open:0", "append:0:%d" % (s + 2), "sync", "close"]
    raise ValueError("workload %d" % widx)


def _apply(state: State, op: str) -> State:
    """Apply one sub-operation; returns a NEW state (immutable updates)."""
    out = dict(state)
    parts = op.split(":")
    kind = parts[0]
    if kind == "create":
        out[parts[1]] = ()
    elif kind == "delete":
        out.pop(parts[1], None)
    elif kind == "rename":
        out[parts[2]] = out.pop(parts[1])
    elif kind == "append":
        out[parts[1]] = out.get(parts[1], ()) + (int(parts[2]),)
    elif kind in ("sync-file", "sync-dir", "sync", "close", "open"):
        pass  # no logical state change
    else:
        raise ValueError(op)
    return out


def _complete_step(state: State, widx: int, step: int) -> State:
    cur = state
    for op in _subs(widx, step):
        cur = _apply(cur, op)
    return cur


def allowed_states(widx: int, step: int, cut: int) -> List[State]:
    """Return the exact allowed-state list for a crash after sub |cut| of
    |step| (workload |widx|).  Index 0 is the state before the step (nothing
    in this step visible); index i+1 is the state after subs [0..i]."""
    state = _prepare(widx)
    for k in range(step):
        state = _complete_step(state, widx, k)
    before = state
    subs = _subs(widx, step)
    if cut < 0 or cut >= len(subs):
        raise ValueError("cut %d out of range for w%d step%d" % (cut, widx, step))
    out = [before]
    cur = before
    for i in range(cut + 1):
        cur = _apply(cur, subs[i])
        out.append(cur)
    return out


def check(widx: int, step: int, cut: int, observed: State):
    """Return (ok, reason).  observed maps file name -> tuple of records.
    A mismatch names the closest allowed state (or 'no allowed state')."""
    allowed = allowed_states(widx, step, cut)
    norm = {k: tuple(v) for k, v in observed.items()}
    if norm in allowed:
        return True, ""
    # Diagnostics: report the smallest symmetric difference to any allowed state.
    best = None
    best_d = None
    for i, cand in enumerate(allowed):
        keys = set(cand) | set(norm)
        d = sum(1 for k in keys if cand.get(k) != norm.get(k))
        if best_d is None or d < best_d:
            best_d, best = d, (i, cand)
    return False, "observed %s; closest allowed prefix %d = %s (diff %d)" % (
        norm, best[0], best[1], best_d)


def selftest():
    """Assert the model reproduces the exact states the E38 agent derived."""
    # W0 step0: create(1) then delete(0) -> {1: ()}
    assert allowed_states(0, 0, 4)[-1] == {"1": ()}
    # W1 step0: delete(0), create(1) -> {1: ()}
    assert allowed_states(1, 0, 4)[-1] == {"1": ()}
    # W2 step0: rename(0->2) -> {1: (), 2: ()}
    assert allowed_states(2, 0, 1)[-1] == {"1": (), "2": ()}
    # W3 step0 final: {1:(1,3), 2:(2,)}
    assert allowed_states(3, 0, 5)[-1] == {"1": (1, 3), "2": (2,)}
    # W3 step1 final: {2:(2,4), 3:(1,3)}
    assert allowed_states(3, 1, 5)[-1] == {"2": (2, 4), "3": (1, 3)}
    # W4 step0 final: {0:(1,2), 2:()}
    assert allowed_states(4, 0, 5)[-1] == {"0": (1, 2), "2": ()}
    # W5 step0 final: {0:(0,1)}, step1 final {0:(0,1,2)}
    assert allowed_states(5, 0, 8)[-1] == {"0": (0, 1)}
    assert allowed_states(5, 1, 8)[-1] == {"0": (0, 1, 2)}
    # W6 step0 final: {0:(1,2), 2:()}, step1 final {0:(1,2,3),3:()}
    assert allowed_states(6, 0, 8)[-1] == {"0": (1, 2), "2": ()}
    assert allowed_states(6, 1, 8)[-1] == {"0": (1, 2, 3), "3": ()}
    # Negative: the agent's canonical bad states must all be rejected.
    bad = [
        (0, 0, 0, {"999": ()}),          # wrong name
        (0, 0, 0, {"0": (999,)}),        # wrong record (never written)
        (1, 0, 4, {"999": (42,)}),       # wrong name + record
        (2, 0, 1, {"5": (), "6": ()}),   # step shape confusion
        (3, 0, 5, {"1": (99, 3), "2": (2,)}),  # impossible history
        (4, 0, 5, {"0": (1, 2), "2": (999,)}), # other file never written
        (5, 0, 8, {"0": (999,)}),        # log value never written
        (6, 0, 8, {"0": (7,)}),          # log value never written
    ]
    for w, s, c, obs in bad:
        ok, _ = check(w, s, c, obs)
        assert not ok, "BAD accepted: w%d s%d c%d %s" % (w, s, c, obs)
    print("e39 state table selftest: %d good + %d bad cases OK" %
          (10, len(bad)))


if __name__ == "__main__":
    selftest()
