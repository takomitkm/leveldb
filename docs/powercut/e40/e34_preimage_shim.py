"""Load ImageVolume from e34-preimage.py (its filename has a hyphen and is not
importable as a module).  e34-preimage.py imports e33_logfile_decode / e33_mft,
so those directories must be on sys.path: locally they are ../e33; on the rig
the files were uploaded next to this shim and this dir is sys.path[0].
"""
import importlib.util
import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
_CANDIDATE_DIRS = [
    _HERE,                                        # rig layout (flat e40 dir)
    os.path.normpath(os.path.join(_HERE, "..", "e34")),
    os.path.normpath(os.path.join(_HERE, "..", "e33")),
]
for _d in reversed(_CANDIDATE_DIRS):
    if os.path.isdir(_d) and _d not in sys.path:
        sys.path.insert(0, _d)


def _find_preimage():
    for d in _CANDIDATE_DIRS:
        p = os.path.join(d, "e34-preimage.py")
        if os.path.exists(p):
            return p
    raise ImportError("e34-preimage.py not found in %s" % _CANDIDATE_DIRS)


def _load():
    spec = importlib.util.spec_from_file_location("e34_preimage_mod",
                                                  _find_preimage())
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


_mod = _load()
ImageVolume = _mod.ImageVolume
