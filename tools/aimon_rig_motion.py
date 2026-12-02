"""Motion library for the quad_small body plan (docs/RIG.md 2).

Clips are written as offsets from the rest pose (docs/RIG.md 3) and use only bone names, so every Aimon rigged on
quad_small plays them. Angles in degrees, screen space (y down): a positive rotation swings a leg's foot forward
(to the left, the way the art faces). Distances are in canvas px at body_height 116 and are scaled by the
caller's body height.

    clips(body_h) -> {name: {"duration": s, "loop": bool, "tracks": [...]}}
    track = {"bone"|"slot": name, "kind": "rot|tx|ty|sx|sy|attachment|root_ty", "keys": [[t, value, interp]]}
"""

import math

SMOOTH, LINEAR, STEP = 1, 0, 2


def _cycle(duration, fn, steps=16, phase=0.0):
    """Keys sampling fn(u) for u in [0, 1) over a looping clip; the last key repeats the first."""
    keys = []
    for i in range(steps + 1):
        u = (i / steps + phase) % 1.0
        keys.append([round(duration * i / steps, 5), round(fn(u), 4), SMOOTH])
    return keys


def _track(target, kind, keys, slot=False):
    return {("slot" if slot else "bone"): target, "kind": kind, "keys": keys}


def walk(body_h, duration=1.0):
    """Lateral-sequence cat walk: hind near, fore near, hind far, fore far, a quarter cycle apart.

    Each leg spends 60 % of the cycle in stance (foot planted, sweeping back as the body passes over it) and
    40 % in swing (foot lifted by flexing the lower joint, brought forward). The spine dips at each fore-foot
    contact, the head counter-bobs a little so the eyes stay steady, the tail swings with the hips.
    """
    s = body_h / 116.0
    tracks = []
    legs = {  # bone prefix: (phase, upper swing amplitude, lower flex while swinging, flex sign)
        "leg_hn": (0.00, 16.0, 34.0, -1.0),   # hind legs flex at the hock: lower part swings back
        "leg_fn": (0.25, 18.0, 38.0, 1.0),    # fore legs flex at the wrist: paw tucks back under
        "leg_hf": (0.50, 14.0, 30.0, -1.0),
        "leg_ff": (0.75, 16.0, 34.0, 1.0),
    }
    stance = 0.6

    def upper(amp):
        def f(u):
            if u < stance:          # planted: forward extreme -> back extreme, linear in time (constant speed)
                return amp * (1.0 - 2.0 * u / stance)
            v = (u - stance) / (1.0 - stance)  # swing: back -> forward, eased
            return amp * (-1.0 + 2.0 * (0.5 - 0.5 * math.cos(math.pi * v)))
        return f

    def lower(flex, sign):
        def f(u):
            if u < stance:
                return 0.0
            v = (u - stance) / (1.0 - stance)
            return sign * flex * math.sin(math.pi * v) ** 1.5
        return f

    for leg, (ph, amp, flex, sign) in legs.items():
        tracks.append(_track(leg + "_up", "rot", _cycle(duration, upper(amp), 24, ph)))
        tracks.append(_track(leg + "_lo", "rot", _cycle(duration, lower(flex, sign), 24, ph)))
    # two dips per cycle (each fore-foot contact), small
    tracks.append(_track("root", "root_ty", _cycle(duration, lambda u: 1.6 * s * (0.5 - 0.5 * math.cos(4 * math.pi * u)), 16)))
    tracks.append(_track("chest", "rot", _cycle(duration, lambda u: 1.5 * math.sin(4 * math.pi * u + 0.6), 16)))
    tracks.append(_track("hips", "rot", _cycle(duration, lambda u: -1.2 * math.sin(4 * math.pi * u), 16)))
    tracks.append(_track("head", "ty", _cycle(duration, lambda u: -1.0 * s * (0.5 - 0.5 * math.cos(4 * math.pi * u + 0.5)), 16)))
    tracks.append(_track("head", "rot", _cycle(duration, lambda u: 1.2 * math.sin(2 * math.pi * u), 16)))
    tracks.append(_track("tail1", "rot", _cycle(duration, lambda u: 6.0 * math.sin(2 * math.pi * u), 16)))
    tracks.append(_track("tail2", "rot", _cycle(duration, lambda u: 5.0 * math.sin(2 * math.pi * u - 0.7), 16)))
    tracks.append(_track("tail3", "rot", _cycle(duration, lambda u: 4.0 * math.sin(2 * math.pi * u - 1.4), 16)))
    return {"duration": duration, "loop": True, "tracks": tracks}


def idle(body_h, duration=6.0):
    """Standing idle: the runtime adds breath, noise and look-at; the clip adds a slow weight shift, a tail
    sway and one blink. Loops seamlessly."""
    s = body_h / 116.0
    tracks = [
        _track("root", "root_ty", _cycle(duration, lambda u: 0.4 * s * math.sin(2 * math.pi * u), 12)),
        _track("hips", "rot", _cycle(duration, lambda u: 0.8 * math.sin(2 * math.pi * u), 12)),
        _track("tail1", "rot", _cycle(duration, lambda u: 7.0 * math.sin(2 * math.pi * u * 2), 24)),
        _track("tail2", "rot", _cycle(duration, lambda u: 6.0 * math.sin(2 * math.pi * u * 2 - 0.8), 24)),
        _track("tail3", "rot", _cycle(duration, lambda u: 6.0 * math.sin(2 * math.pi * u * 2 - 1.6), 24)),
        _track("tail4", "rot", _cycle(duration, lambda u: 5.0 * math.sin(2 * math.pi * u * 2 - 2.4), 24)),
        _track("ear_far", "rot", [[0, 0, SMOOTH], [3.9, 0, SMOOTH], [4.0, -9, SMOOTH], [4.12, 3, SMOOTH],
                                  [4.3, 0, SMOOTH], [duration, 0, SMOOTH]]),
        _track("face", "attachment", [[0, 0, STEP], [2.2, 1, STEP], [2.34, 0, STEP], [duration, 0, STEP]], slot=True),
    ]
    return {"duration": duration, "loop": True, "tracks": tracks}


def look_around(body_h, duration=4.4):
    """The drawn look_around clip's beats (clips.plan.json): head turns toward the viewer with the body a
    little later, looks up and to the right with ears perked, holds, comes back, glances down left, back to
    rest. Paws never move."""
    s = body_h / 116.0
    head = [[0, 0, SMOOTH], [0.5, -6, SMOOTH], [1.1, -14, SMOOTH], [2.0, -13, SMOOTH], [2.5, 0, SMOOTH],
            [3.0, 9, SMOOTH], [3.4, 8, SMOOTH], [duration, 0, SMOOTH]]
    head_ty = [[0, 0, SMOOTH], [1.1, -2.0 * s, SMOOTH], [2.0, -2.0 * s, SMOOTH], [2.5, 0, SMOOTH],
               [3.0, 1.0 * s, SMOOTH], [duration, 0, SMOOTH]]
    neck = [[0, 0, SMOOTH], [0.7, -3, SMOOTH], [1.3, -5, SMOOTH], [2.1, -5, SMOOTH], [2.6, 0, SMOOTH],
            [3.1, 3, SMOOTH], [duration, 0, SMOOTH]]
    chest = [[0, 0, SMOOTH], [0.9, -1.5, SMOOTH], [2.2, -1.5, SMOOTH], [2.8, 0.8, SMOOTH], [duration, 0, SMOOTH]]
    eyes_x = [[0, 0, SMOOTH], [1.1, 1.2 * s, SMOOTH], [2.0, 1.2 * s, SMOOTH], [2.5, 0, SMOOTH],
              [3.0, -1.2 * s, SMOOTH], [3.4, -1.2 * s, SMOOTH], [duration, 0, SMOOTH]]
    eyes_y = [[0, 0, SMOOTH], [1.1, -1.0 * s, SMOOTH], [2.0, -1.0 * s, SMOOTH], [2.5, 0, SMOOTH],
              [3.0, 0.8 * s, SMOOTH], [3.4, 0.8 * s, SMOOTH], [duration, 0, SMOOTH]]
    ears = [[0, 0, SMOOTH], [1.0, -6, SMOOTH], [1.15, -4, SMOOTH], [2.1, -4, SMOOTH], [2.6, 0, SMOOTH],
            [duration, 0, SMOOTH]]
    tracks = [
        _track("head", "rot", head), _track("head", "ty", head_ty), _track("neck", "rot", neck),
        _track("chest", "rot", chest), _track("eyes", "tx", eyes_x), _track("eyes", "ty", eyes_y),
        _track("ear_near", "rot", ears), _track("ear_far", "rot", [[k[0], -k[1], SMOOTH] for k in ears]),
        _track("tail1", "rot", [[0, 0, SMOOTH], [1.2, 8, SMOOTH], [2.4, -4, SMOOTH], [duration, 0, SMOOTH]]),
        _track("face", "attachment", [[0, 0, STEP], [2.5, 1, STEP], [2.62, 0, STEP], [duration, 0, STEP]], slot=True),
    ]
    return {"duration": duration, "loop": False, "tracks": tracks}


def clips(body_h):
    return {"idle": idle(body_h), "walk": walk(body_h), "look_around": look_around(body_h)}
