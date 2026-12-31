"""Independent CPU fixtures. FP32 inputs, products and sums are exact dyadics."""
import struct

WORDS = 2112
GUARD = struct.pack("<I", 0xdeadbeef)


def fixtures(sample=b""):
    inputs, outputs = bytearray(), []

    def floats(values):
        return struct.pack("<%df" % len(values), *values)

    def integers(values):
        return struct.pack("<%di" % len(values), *values)

    def write(index, data):
        start = (index * WORDS + index + 1) * 4
        if len(data) > (WORDS - 8) * 4:
            raise ValueError("fixture exceeds guard")
        buffers[start:start+len(data)] = data

    def reset(*data):
        buffers[:] = GUARD * (4 * WORDS)
        for i, value in enumerate(data):
            write(i, value)
        if sample:
            if len(sample) != 16:
                raise ValueError("invalid sample tag")
            buffers[-32:-16] = sample
        inputs.extend(buffers)

    def after(name, groups, index, data, local=128):
        write(index, data)
        outputs.append((name, groups, local, bytes(buffers)))

    def signal(n, seed):
        return [((i * seed + 3) % 43 - 21) / 16 for i in range(n)]

    buffers = bytearray()
    x = signal(1003, 7)
    y = signal(1003, 17)
    reset(floats(x), floats(y))
    z = [a + b for a, b in zip(x, y)]
    after("vec_add", 8, 2, floats(z))
    z = [a * b for a, b in zip(z, y)]
    after("vec_mul", 8, 2, floats(z))
    after("vec_add", 8, 3, floats([a + b for a, b in zip(x, z)]))

    reset(floats(x))
    values = x
    for index in range(1, 4):
        values = [sum(values[i:i+16]) for i in range(0, len(values), 16)]
        after("chunk_sum", 1, index, floats(values))
    if values != [sum(x)]:
        raise ValueError("reduction reference")

    a, b, bias = signal(131 * 11, 3), signal(11, 19), signal(131, 11)
    reset(floats(a), floats(b), floats(bias))
    v = [sum(p*q for p, q in zip(a[i:i+11], b)) for i in range(0, len(a), 11)]
    after("gemv", 2, 3, floats([p + q for p, q in zip(v, bias)]))
    after("gemv", 2, 3, floats(v))

    a, b, bias = signal(17 * 11, 13), signal(11 * 9, 5), signal(9, 2)
    reset(floats(a), floats(b), floats(bias))
    matrix = [bias[j] + sum(a[i*11+k]*b[k*9+j] for k in range(11))
              for i in range(17) for j in range(9)]
    after("gemm", 2, 3, floats(matrix))

    x = signal(2049, 31)
    x[47] = x[1071] = 9.0  # tie in the same partition, first wins
    reset(floats(x))
    indices = [max(range(i, len(x), 1024), key=x.__getitem__) for i in range(1024)]
    if max(indices, key=x.__getitem__) != x.index(max(x)):
        raise ValueError("argmax reference")
    after("argmax_f32_parts", 4, 1, b"".join(struct.pack("<fi", x[i], i) for i in indices), 256)

    keys = [i % 8 if i % 5 == 0 else 0 for i in range(1003)]
    reset(integers(keys), integers([0] * 8))
    after("atomic_hist", 8, 1, integers([keys.count(i) for i in range(8)]))

    reset()
    write(0, integers([i * 7 + 3 for i in range(384)]))
    write(1, integers([(i ^ 16) * 7 + 8 for i in range(384)]))
    after("exchange", 3, 2, integers([(i ^ 80) * 7 + 8 for i in range(259)]))

    for bits in (8, 4):
        blocks, result = bytearray(), []
        for i in range(16):
            scale = (1.0, 0.5, 2.0, 0.125, 0.75)[i % 5]
            q = [((i + j*37) % (1 << bits)) - (1 << (bits-1)) for j in range(32)]
            blocks.extend(struct.pack("<e", scale))
            if bits == 8:
                blocks.extend(struct.pack("<32b", *q))
            else:
                blocks.extend((q[j]+8) | ((q[j+16]+8) << 4) for j in range(16))
            if i >= 8:
                result.extend(scale * v for v in q)
        reset(blocks)
        after(f"q{bits}_0_row", 1, 1, floats(result))

    if sample:
        reset(integers([11, 17]))
        write(0, integers([11+259, 17+3*259]))
        write(1, integers(list(range(11, 11+259))))
        after("tickets", 3, 2, integers(list(range(17, 17+3*259, 3))))

    # Encode a logical matrix into ggml Q6_K. The oracle dots the unencoded
    # values directly, independently of the kernel's load and decode sequence.
    blocks, result = bytearray(), []
    x = signal(512, 31)
    for row in range(17):
        weights = []
        for block in range(2):
            d = (0.5, 0.25, 1.0)[(row + block) % 3]
            scales = [((row + i*3 + block) % 15) - 7 for i in range(16)]
            packed = bytearray(192)
            for i in range(256):
                value = (row*7 + i*17 + block*3) % 64
                weights.append((value - 32) * scales[i//16] * d)
                packed[(i//128)*64 + i%64] |= (value & 15) << (4*((i//64) % 2))
                packed[128 + (i//128)*32 + i%32] |= (value >> 4) << (2*((i//32) % 4))
            blocks.extend(packed + struct.pack("<16be", *scales, d))
        result.append(sum(a*b for a, b in zip(weights, x)))
    reset(blocks, floats(x))
    after("q6k_gemv", 1, 2, floats(result))
    return bytes(inputs), outputs
