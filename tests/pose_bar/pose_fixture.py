"""Synthetic two-stroke classes and pack limits for the ARM replay."""
import struct
import zlib

LIFT = (-32768, 0)
POINTS = 1536
STRIDE = 6176


def curve(anchors, count):
    """Sample an original smooth test stroke, preserving its two endpoints."""
    out = []
    last = len(anchors) - 1
    for i in range(count):
        u = last * i / (count - 1)
        j = min(last - 1, int(u))
        t = u - j
        a, b, c, d = (anchors[k] for k in (max(0, j - 1), j, j + 1, min(last, j + 2)))
        out.append(tuple(round((2*y + (-x+z)*t + (2*x-5*y+4*z-w)*t*t +
                                (-x+3*y-3*z+w)*t*t*t)/2)
                         for x, y, z, w in zip(a, b, c, d)))
    return out


def join(strokes):
    out = []
    for stroke in strokes:
        if out:
            out.append(LIFT)
        out.extend(stroke)
    return out


def subject():
    # Synthetic test portrait: looking back, fingers loosely touching the
    # collar. Sparse features and cloth folds reveal unintended connectors.
    main = [
        curve([(-187,-447),(-286,-533),(-324,-671),(-287,-826),(-175,-910),(-30,-929),
               (106,-862),(155,-740),(207,-676),(162,-646),(149,-552),(90,-508),
               (29,-517),(26,-428),(205,-336),(310,-209),(396,38),(452,331),(453,743)], 338),
        curve([(-187,-447),(-214,-375),(-358,-312),(-498,-216),(-541,-42),
               (-504,189),(-439,469),(-461,763),(-91,819),(276,797),(453,743)], 170),
        curve([(-357,-170),(-362,34),(-303,218),(-342,440),(-342,752)], 113),
    ]
    detail = [
        curve([(-287,-695),(-204,-752),(-146,-838),(-116,-881),(-60,-803),(80,-739),(148,-745)], 89),
        curve([(-287,-637),(-233,-613),(-221,-538),(-169,-492),(-88,-483),(29,-517)], 68),
        curve([(19,-709),(52,-724),(83,-715),(101,-703)], 25),
        curve([(48,-674),(68,-668),(91,-675)], 19),
        curve([(98,-582),(115,-578),(139,-590)], 21),
        curve([(19,-414),(84,-364),(92,-307),(19,-281),(-42,-325),(-79,-372)], 61),
        curve([(-298,212),(-205,246),(-87,204),(5,132),(73,13),(121,-110),
               (159,-224),(183,-240),(191,-219),(165,-147),(156,-89),(219,-144),
               (263,-165),(287,-145),(271,-122),(218,-81),(188,-28),(208,24),
               (177,92),(100,163),(5,293),(-116,397),(-237,423),(-337,391)], 211),
        curve([(226,-90),(239,-60),(211,-26),(197,-7)], 33),
        curve([(235,-35),(237,-13),(212,21)], 30),
        curve([(278,251),(302,377),(319,530),(304,725)], 64),
        curve([(-153,605),(-69,644),(63,659),(179,637)], 44),
    ]
    return join(main + detail), len(join(main)) + 1


def long_path():
    # Single stroke, 1536 coordinates: exercise all six repeated joins.
    anchors = [(x, -840 + row*112) for row in range(16)
               for x in ((-810, -490, 0, 490, 810) if row % 2 == 0 else (810, 490, 0, -490, -810))]
    return curve(anchors, POINTS), 0


def make_record(label, geometry):
    points, cut = geometry
    assert len(label.encode()) < 24 and 2 <= len(points) <= POINTS
    assert all((x, y) == LIFT or max(abs(x), abs(y)) <= 1000 for x, y in points)
    xy = b"".join(struct.pack("<hh", x, y) for x, y in points)
    return struct.pack("<24sHH4x6144s", label.encode(), len(points), cut, xy)


def fixture(kind):
    assert kind in ("good", "count", "oversize")
    body = bytearray(make_record("回眸与衣领", subject()) + make_record("连续长线", long_path()))
    for i in range(2, 12):
        body.extend(make_record(f"线条边界 {i:02}", ([(-900, -900), (900, 900)], 0)))
    assert len(body) == 12 * STRIDE
    if kind == "count":
        # Keep the header, length and CRC valid; the final record alone fails.
        struct.pack_into("<H", body, 11*STRIDE + 24, POINTS + 1)
    data = struct.pack("<4sHHII", b"S1PG", 3, 12, len(body), zlib.crc32(body)) + body
    return data + (b"\0" if kind == "oversize" else b"")
