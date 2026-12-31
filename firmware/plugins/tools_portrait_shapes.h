/* Original portraits, top-down. Reuse each outer contour at both
 * precisions: v1 fallback keeps its original gestures, v2 adds fine strokes. */
#ifndef TOOLS_PORTRAIT_SHAPES_H
#define TOOLS_PORTRAIT_SHAPES_H

#define POSE_PT(x, y) {x, y}
#define P {S1_LV_POSE_BREAK, 0}
#define POSE_STAND_OUTLINE \
    POSE_PT(-8,-96),POSE_PT(0,-100),POSE_PT(9,-99),POSE_PT(16,-94),POSE_PT(19,-87), \
    POSE_PT(18,-82),POSE_PT(22,-77),POSE_PT(18,-75),POSE_PT(17,-69),POSE_PT(11,-68), \
    POSE_PT(10,-62),POSE_PT(20,-60),POSE_PT(29,-55),POSE_PT(35,-45),POSE_PT(40,-32), \
    POSE_PT(40,-24),POSE_PT(34,-17),POSE_PT(23,-9),POSE_PT(19,-9),POSE_PT(21,3), \
    POSE_PT(18,20),POSE_PT(16,38),POSE_PT(15,53),POSE_PT(13,72),POSE_PT(14,85), \
    POSE_PT(20,91),POSE_PT(25,94),POSE_PT(25,98),POSE_PT(12,99),POSE_PT(4,95), \
    POSE_PT(3,89),POSE_PT(3,72),POSE_PT(1,53),POSE_PT(3,39),POSE_PT(1,19), \
    POSE_PT(-9,40),POSE_PT(-17,53),POSE_PT(-23,66),POSE_PT(-31,82),POSE_PT(-32,88), \
    POSE_PT(-29,94),POSE_PT(-31,97),POSE_PT(-43,95),POSE_PT(-46,91),POSE_PT(-43,83), \
    POSE_PT(-37,62),POSE_PT(-32,46),POSE_PT(-29,32),POSE_PT(-28,16),POSE_PT(-24,1), \
    POSE_PT(-17,-14),POSE_PT(-17,-26),POSE_PT(-23,-18),POSE_PT(-29,-9),POSE_PT(-30,2), \
    POSE_PT(-33,7),POSE_PT(-37,7),POSE_PT(-37,1),POSE_PT(-39,3),POSE_PT(-41,0), \
    POSE_PT(-38,-11),POSE_PT(-34,-21),POSE_PT(-31,-38),POSE_PT(-26,-50),POSE_PT(-22,-57), \
    POSE_PT(-11,-62),POSE_PT(-7,-68),POSE_PT(-12,-76),POSE_PT(-14,-85),POSE_PT(-12,-92), \
    POSE_PT(-8,-96)
#define POSE_STAND_GESTURE \
    POSE_PT(27,-43),POSE_PT(30,-34),POSE_PT(31,-28),POSE_PT(23,-22),POSE_PT(18,-19), \
    POSE_PT(17,-15),POSE_PT(19,-9)

/* Weight on the near leg, with one hand at the hip. */
static const int8_t k_pose_stand[][2] = {
    POSE_STAND_OUTLINE, P, POSE_STAND_GESTURE,
};
enum { POSE_STAND_DETAIL_AT = sizeof((const int8_t[][2]){POSE_STAND_OUTLINE}) / 2u + 1u };
#define POSE_HAIR_OUTLINE \
    POSE_PT(-7,-96),POSE_PT(3,-99),POSE_PT(13,-98),POSE_PT(21,-93),POSE_PT(25,-86), \
    POSE_PT(25,-77),POSE_PT(23,-70),POSE_PT(18,-64),POSE_PT(17,-59),POSE_PT(28,-54), \
    POSE_PT(34,-45),POSE_PT(38,-30),POSE_PT(42,-13),POSE_PT(46,-1),POSE_PT(48,9), \
    POSE_PT(46,14),POSE_PT(42,13),POSE_PT(40,6),POSE_PT(37,9),POSE_PT(35,7), \
    POSE_PT(36,-2),POSE_PT(30,-16),POSE_PT(24,-29),POSE_PT(22,-16),POSE_PT(24,-4), \
    POSE_PT(27,8),POSE_PT(25,25),POSE_PT(19,42),POSE_PT(16,55),POSE_PT(16,72), \
    POSE_PT(13,88),POSE_PT(19,93),POSE_PT(20,98),POSE_PT(11,100),POSE_PT(2,96), \
    POSE_PT(2,88),POSE_PT(4,72),POSE_PT(3,57),POSE_PT(4,42),POSE_PT(2,24), \
    POSE_PT(-6,43),POSE_PT(-11,58),POSE_PT(-18,77),POSE_PT(-19,87),POSE_PT(-25,95), \
    POSE_PT(-36,97),POSE_PT(-40,94),POSE_PT(-37,89),POSE_PT(-31,85),POSE_PT(-24,62), \
    POSE_PT(-24,54),POSE_PT(-20,37),POSE_PT(-19,20),POSE_PT(-20,6),POSE_PT(-15,-11), \
    POSE_PT(-15,-27),POSE_PT(-26,-42),POSE_PT(-39,-56),POSE_PT(-41,-63),POSE_PT(-37,-72), \
    POSE_PT(-24,-86),POSE_PT(-15,-92),POSE_PT(-11,-90),POSE_PT(-12,-86),POSE_PT(-18,-83), \
    POSE_PT(-24,-75),POSE_PT(-28,-63),POSE_PT(-18,-59),POSE_PT(-14,-57),POSE_PT(-7,-61), \
    POSE_PT(-6,-66),POSE_PT(-11,-71),POSE_PT(-14,-78),POSE_PT(-14,-86),POSE_PT(-7,-96)
#define POSE_HAIR_GESTURE \
    POSE_PT(-11,-83),POSE_PT(-6,-85),POSE_PT(0,-88),POSE_PT(5,-93)

/* One hand brushes the hair; the other falls loosely beside the thigh. */
static const int8_t k_pose_hair[][2] = {
    POSE_HAIR_OUTLINE, P, POSE_HAIR_GESTURE,
};
enum { POSE_HAIR_DETAIL_AT = sizeof((const int8_t[][2]){POSE_HAIR_OUTLINE}) / 2u + 1u };
#define POSE_FOLDED_OUTLINE \
    POSE_PT(-25,-92),POSE_PT(-15,-98),POSE_PT(1,-100),POSE_PT(15,-97),POSE_PT(28,-91), \
    POSE_PT(34,-81),POSE_PT(34,-55),POSE_PT(40,-43),POSE_PT(38,-32),POSE_PT(28,-28), \
    POSE_PT(29,-21),POSE_PT(48,-15),POSE_PT(58,-7),POSE_PT(64,6),POSE_PT(70,23), \
    POSE_PT(76,45),POSE_PT(77,61),POSE_PT(72,73),POSE_PT(61,78),POSE_PT(49,80), \
    POSE_PT(50,87),POSE_PT(53,98),POSE_PT(29,100),POSE_PT(5,99),POSE_PT(-21,98), \
    POSE_PT(-50,96),POSE_PT(-47,84),POSE_PT(-60,79),POSE_PT(-71,69),POSE_PT(-75,59), \
    POSE_PT(-74,35),POSE_PT(-63,6),POSE_PT(-58,-5),POSE_PT(-46,-15),POSE_PT(-25,-23), \
    POSE_PT(-22,-30),POSE_PT(-29,-39),POSE_PT(-34,-48),POSE_PT(-34,-58),POSE_PT(-38,-66), \
    POSE_PT(-37,-77),POSE_PT(-33,-86),POSE_PT(-25,-92)
#define POSE_FOLDED_GESTURE \
    POSE_PT(-31,-59),POSE_PT(-19,-64),POSE_PT(-6,-71),POSE_PT(4,-82),POSE_PT(14,-69), \
    POSE_PT(25,-63),POSE_PT(30,-58),POSE_PT(29,-49),POSE_PT(24,-39),POSE_PT(16,-30), \
    POSE_PT(7,-25),POSE_PT(-3,-24),POSE_PT(-14,-29),POSE_PT(-22,-36),P, \
    POSE_PT(-51,23),POSE_PT(-53,35),POSE_PT(-51,49),POSE_PT(-33,44),POSE_PT(-10,37), \
    POSE_PT(13,31),POSE_PT(25,25),POSE_PT(36,25),POSE_PT(48,30),POSE_PT(49,34), \
    POSE_PT(36,35),POSE_PT(23,40),POSE_PT(13,47),POSE_PT(-6,58),POSE_PT(-23,66), \
    POSE_PT(-44,72),P,POSE_PT(56,42),POSE_PT(51,52),POSE_PT(34,48), \
    POSE_PT(21,46)

/* Waist-up, near fingers resting above the opposite elbow. */
static const int8_t k_pose_folded[][2] = {
    POSE_FOLDED_OUTLINE, P, POSE_FOLDED_GESTURE,
};
enum { POSE_FOLDED_DETAIL_AT = sizeof((const int8_t[][2]){POSE_FOLDED_OUTLINE}) / 2u + 1u };
#define POSE_SEATED_OUTLINE \
    POSE_PT(-49,-94),POSE_PT(-31,-100),POSE_PT(-17,-97),POSE_PT(-9,-89),POSE_PT(-7,-81), \
    POSE_PT(-4,-73),POSE_PT(3,-67),POSE_PT(1,-63),POSE_PT(-4,-62),POSE_PT(-5,-53), \
    POSE_PT(-10,-49),POSE_PT(-19,-50),POSE_PT(-20,-43),POSE_PT(-4,-34),POSE_PT(6,-24), \
    POSE_PT(9,-12),POSE_PT(15,1),POSE_PT(21,5),POSE_PT(49,0),POSE_PT(61,1), \
    POSE_PT(70,7),POSE_PT(73,15),POSE_PT(72,25),POSE_PT(65,40),POSE_PT(59,57), \
    POSE_PT(55,75),POSE_PT(59,80),POSE_PT(70,86),POSE_PT(72,92),POSE_PT(67,97), \
    POSE_PT(53,98),POSE_PT(43,92),POSE_PT(40,86),POSE_PT(41,57),POSE_PT(45,36), \
    POSE_PT(41,38),POSE_PT(25,70),POSE_PT(10,77),POSE_PT(5,84),POSE_PT(2,93), \
    POSE_PT(-15,99),POSE_PT(-24,95),POSE_PT(-21,90),POSE_PT(-12,85),POSE_PT(-4,70), \
    POSE_PT(9,59),POSE_PT(13,44),POSE_PT(-1,49),POSE_PT(-18,50),POSE_PT(-39,48), \
    POSE_PT(-55,42),POSE_PT(-62,33),POSE_PT(-63,22),POSE_PT(-60,10),POSE_PT(-56,-5), \
    POSE_PT(-54,-19),POSE_PT(-54,-28),POSE_PT(-62,-37),POSE_PT(-63,-47),POSE_PT(-60,-60), \
    POSE_PT(-60,-74),POSE_PT(-56,-86),POSE_PT(-49,-94)
#define POSE_SEATED_GESTURE \
    POSE_PT(-40,-26),POSE_PT(-34,-15),POSE_PT(-27,4),POSE_PT(-19,17),POSE_PT(1,15), \
    POSE_PT(22,12),POSE_PT(34,5),POSE_PT(44,4),POSE_PT(50,7),POSE_PT(52,12), \
    POSE_PT(45,16),POSE_PT(37,17),POSE_PT(-8,30),POSE_PT(-25,29),POSE_PT(-34,22), \
    POSE_PT(-40,13)

/* Three-quarter profile, forearm resting along the raised thigh. */
static const int8_t k_pose_seated[][2] = {
    POSE_SEATED_OUTLINE, P, POSE_SEATED_GESTURE,
};
enum { POSE_SEATED_DETAIL_AT = sizeof((const int8_t[][2]){POSE_SEATED_OUTLINE}) / 2u + 1u };

#undef P
#undef POSE_PT
/* MC892 is little-endian; these int16 pairs are also v2 wire bytes. */
#define POSE_PT(x, y) {10 * (x), 10 * (y)}
#define P {S1_LV_POSE_V2_BREAK, 0}
static const int16_t k_pose_stand_v2[][2] = {
    POSE_STAND_OUTLINE, P, POSE_STAND_GESTURE,
    P,{-113,-825},{-77,-889},{-24,-920},{28,-924},{83,-897},{132,-854},
    P,{-88,-791},{-57,-763},{-46,-728},{-10,-687},{33,-666},{77,-671},{121,-690},
    P,{-76,-587},{-17,-556},{47,-553},{107,-579},
    P,{268,-290},{222,-259},{181,-224},{161,-193},{151,-166},{171,-143},
    P,{196,-198},{164,-176},{163,-149},
    P,{-365,-93},{-345,-57},{-344,-12},{-350,19},
    P,{-380,-26},{-369,9},{-379,21},
};
#undef POSE_STAND_OUTLINE
#undef POSE_STAND_GESTURE
static const int16_t k_pose_hair_v2[][2] = {
    POSE_HAIR_OUTLINE, P, POSE_HAIR_GESTURE,
    P,{197,-812},{172,-864},{123,-904},{64,-911},{5,-880},{-64,-817},
    P,{-62,-777},{-73,-731},{-46,-685},{-4,-651},{47,-642},{99,-653},{151,-677},
    P,{-82,-874},{-129,-847},{-149,-816},
    P,{-111,-825},{-150,-793},{-177,-756},
    P,{-220,-711},{-230,-669},{-205,-623},{-151,-602},
    P,{-132,-529},{-53,-503},{32,-510},{101,-548},
    P,{365,-22},{391,-9},{403,37},{426,81},{437,111},
    P,{416,1},{430,39},{448,102},
};
#undef POSE_HAIR_OUTLINE
#undef POSE_HAIR_GESTURE
static const int16_t k_pose_folded_v2[][2] = {
    POSE_FOLDED_OUTLINE, P, POSE_FOLDED_GESTURE,
    P,{330,307},{368,288},{419,298},{456,315},
    P,{241,334},{283,313},{329,309},
    P,{209,359},{272,335},{318,337},{353,344},
    P,{232,386},{279,358},{322,355},
    P,{51,462},{5,482},{-41,509},{-82,538},
    P,{-517,442},{-520,529},{-480,602},{-420,643},
    P,{604,465},{586,542},{552,595},{496,633},{415,649},{344,646},
    P,{-251,-226},{-199,-161},{-124,-126},{-47,-115},{46,-128},{131,-157},{203,-217},
};
#undef POSE_FOLDED_OUTLINE
#undef POSE_FOLDED_GESTURE
static const int16_t k_pose_seated_v2[][2] = {
    POSE_SEATED_OUTLINE, P, POSE_SEATED_GESTURE,
    P,{-541,-755},{-475,-832},{-393,-876},{-300,-892},{-223,-873},{-162,-828},
    P,{-403,-724},{-416,-665},{-393,-612},{-353,-596},{-333,-561},{-286,-521},{-229,-497},{-190,-500},
    P,{-316,-437},{-272,-390},{-195,-364},{-124,-358},
    P,{422,71},{461,64},{484,80},{498,108},
    P,{382,104},{424,91},{453,105},{469,132},
    P,{357,137},{397,122},{429,130},{445,150},
    P,{-349,165},{-345,222},{-296,267},
    P,{-143,360},{-44,344},{87,312},{214,262},{301,210},
};
#undef POSE_SEATED_OUTLINE
#undef POSE_SEATED_GESTURE

#undef P
#undef POSE_PT
/* Side sit with the far hand planted and the other reaching diagonally.
 * Use a single contour and a lighter pass for the face and fingertips. */
#define P {S1_LV_POSE_BREAK, 0}
static const int8_t k_pose_stretch[][2] = {
    {5,-3},{-42,-68},{-61,-81},{-52,-79},{-61,-89},{-50,-82},{-58,-94},
    {-48,-84},{-53,-98},{-42,-87},{-41,-94},{-35,-74},{12,-24},{23,-20},
    P,{23,-20},{27,-27},{18,-37},{23,-52},{30,-58},{39,-59},
    {51,-49},{51,-40},{40,-22},{49,-15},P,{49,-15},{57,-10},
    {60,0},{58,81},{77,91},{48,90},{44,18},P,{48,2},
    {43,17},{27,40},{35,65},{32,83},{19,93},{-1,92},P,
    {5,-3},{-5,8},{-1,22},{-3,33},{-25,48},{-33,61},P,
    {-47,75},{-9,58},{1,59},{7,66},{0,75},{-49,88},{-68,97},
    {-77,92},{-73,81},{-46,73},P,{-66,78},{-43,60},{-22,63},
    P,{-35,85},{-15,90},{1,79},{8,86},{4,94},{-9,99},
    {-59,94},P,{-1,18},{18,18},{33,24},{43,18},P,
    {-3,33},{11,40},{27,42},
};
#undef P
#define P {S1_LV_POSE_V2_BREAK, 0}
static const int16_t k_pose_stretch_v2[][2] = {
    {50,-35},{-160,-307},{-254,-462},{-418,-678},{-470,-725},{-609,-808},{-601,-820},
    {-524,-793},{-612,-874},{-611,-891},{-500,-820},{-581,-928},{-579,-942},{-562,-939},
    {-477,-843},{-528,-979},{-508,-982},{-425,-866},{-427,-936},{-408,-943},{-382,-789},
    {-354,-735},{-271,-662},{-89,-447},{21,-355},{118,-244},{164,-218},{231,-204},
    P,{231,-204},{261,-226},{273,-270},{225,-289},{204,-350},{182,-372},
    {212,-412},{229,-516},{253,-552},{295,-583},{393,-592},{470,-557},{512,-488},
    {508,-396},{430,-290},{404,-216},{424,-178},{493,-146},P,{493,-146},
    {538,-129},{570,-99},{597,-2},{577,291},{595,461},{574,675},{579,805},
    {604,835},{766,897},{772,913},{509,912},{480,897},{452,537},{470,327},
    {435,177},P,{477,15},{435,171},{274,403},{281,468},{332,580},
    {349,652},{344,754},{317,831},{262,897},{192,928},{103,940},{-12,924},
    P,{50,-35},{-19,15},{-53,81},{-52,133},{-12,185},{-6,217},
    {-7,272},{-27,331},{-73,372},{-252,477},{-300,534},{-327,608},P,
    {-466,755},{-239,637},{-85,580},{14,590},{51,620},{70,660},{54,718},
    {2,754},{-362,860},{-493,878},{-678,970},{-715,968},{-766,923},{-764,852},
    {-730,813},{-602,756},{-458,728},P,{-658,782},{-554,673},{-432,597},
    {-348,590},{-219,628},P,{-346,855},{-146,897},{-81,821},{13,790},
    {66,812},{84,858},{72,902},{38,942},{-13,969},{-93,986},{-255,980},
    {-489,928},{-589,936},P,{96,-270},{95,-218},{113,-177},{212,-117},
    {317,-116},{439,-166},P,{158,-227},{218,-189},{266,-181},P,
    {-12,185},{82,200},{185,177},{259,224},{325,240},{383,225},{431,181},
    P,{-27,331},{108,400},{266,416},P,{19,597},{98,619},
    {150,662},P,{31,585},{121,553},{202,559},{287,617},{343,693},
    P,{8,597},{-41,671},{-35,755},P,{-458,608},{-479,639},
    {-482,677},{-436,813},{-408,851},P,{570,897},{624,912},P,
    {-697,851},{-755,878},P,{-689,897},{-735,924},P,{-593,912},
    {-470,782},P,{216,-435},{265,-455},{289,-493},{319,-449},{362,-424},
    {373,-393},{401,-419},{418,-416},{420,-384},{389,-366},P,{273,-270},
    {317,-280},{354,-312},P,{227,-404},{251,-394},{277,-400},P,
    {235,-427},{281,-424},P,{212,-331},{243,-327},P,{474,-339},
    {504,-276},{489,-212},{516,-234},{528,-276},{523,-353},{500,-393},P,
    {-435,-697},{-370,-755},P,{-447,-743},{-470,-778},{-470,-812},P,
    {-270,-500},{-189,-551},P,{470,327},{518,341},{578,327},P,
    {477,805},{529,811},{578,793},P,{581,870},{670,912},P,
    {566,886},{639,916},
};
#undef P
enum { POSE_STRETCH_DETAIL_AT = 129 };
#endif
