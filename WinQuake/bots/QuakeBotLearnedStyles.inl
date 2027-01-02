// Styles that characters settled on in training, as {Aggression, Patience,
// Range, RocketTaste}: 20-minute matches, each judged over at least 200 periods.
// They replace those four of a character's seed; the rest of it, and every
// character not here, stay as they were. Some of the changes can be luck.
// tests/train_bots.py --share writes the rows, from "style" in BotProfiles
// files, in thousandths there.
const struct { const TCHAR* Name; float Knobs[FQuakeBotStyle::KnobCount]; } LearnedStyles[] = {
    {TEXT("BitRot"), {0.534f, 0.639f, 0.394f, 0.442f}},
    {TEXT("Bitterman"), {0.534f, 0.538f, 0.468f, 0.501f}},
    {TEXT("Bones"), {0.930f, 0.528f, 0.070f, 0.534f}},
    {TEXT("Danold"), {0.178f, 0.067f, 0.068f, 0.255f}},
    {TEXT("Grunt"), {0.533f, 0.822f, 0.684f, 0.532f}},
    {TEXT("Keel"), {0.879f, 0.163f, 0.120f, 0.530f}},
    {TEXT("Lord Vader"), {0.374f, 0.300f, 0.528f, 0.600f}},
    {TEXT("NullRoute"), {0.469f, 0.676f, 0.723f, 0.378f}},
    {TEXT("Rix"), {0.770f, 0.316f, 0.832f, 0.240f}},
    {TEXT("Romero"), {0.032f, 0.900f, 0.500f, 0.965f}},
    {TEXT("RustByte"), {0.310f, 0.869f, 0.850f, 0.248f}},
    {TEXT("Sarge"), {0.777f, 0.224f, 0.188f, 0.542f}},
    {TEXT("ScudWire"), {0.666f, 0.489f, 0.682f, 0.988f}},
    {TEXT("VoodooRush"), {0.650f, 0.376f, 0.450f, 0.542f}},
    {TEXT("Zombie"), {0.128f, 0.425f, 0.314f, 0.870f}},
};
