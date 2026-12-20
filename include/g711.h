#ifndef G711_H
#define G711_H

#include <QtGlobal>

// ITU-T G.711 μ-law, bit-exact with the reference implementation.
// Linear samples are 16-bit; μ-law bytes are bit-inverted as on the wire
// (silence is 0xFF).
namespace g711 {

inline quint8 linearToULaw(qint16 sample)
{
    // Works on 14-bit magnitudes like the reference, so negative samples
    // round the same way.
    constexpr int bias = 0x84 >> 2; // 33
    constexpr int clip = 8158;     // keeps pcm + bias in the top segment

    int pcm = sample >> 2;
    int mask = 0xFF;
    if (pcm < 0) {
        pcm = -pcm;
        mask = 0x7F;
    }
    if (pcm > clip)
        pcm = clip;
    pcm += bias;

    // Segment s covers biased values up to (0x40 << s) - 1.
    int seg = 0;
    while (seg < 7 && pcm > (0x40 << seg) - 1)
        ++seg;

    const int mantissa = (pcm >> (seg + 1)) & 0x0F;
    return quint8(((seg << 4) | mantissa) ^ mask);
}

inline qint16 uLawToLinear(quint8 byte)
{
    const quint8 u = quint8(~byte);
    const int t = (((u & 0x0F) << 3) + 0x84) << ((u >> 4) & 0x07);
    return qint16((u & 0x80) ? (0x84 - t) : (t - 0x84));
}

} // namespace g711

#endif // G711_H
