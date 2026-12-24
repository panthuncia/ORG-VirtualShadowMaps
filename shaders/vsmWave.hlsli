// The virtual shadow map library's wave helpers: lane arithmetic over a 128-bit wave mask (WaveActiveBallot).
#ifndef VSM_WAVE_HLSLI
#define VSM_WAVE_HLSLI

uint VsmCountBits128(uint4 m)
{
    return countbits(m.x) + countbits(m.y) + countbits(m.z) + countbits(m.w);
}

// The number of lanes in mask before laneIndex.
uint VsmLaneRankInGroup(uint4 mask, uint laneIndex)
{
    uint word = laneIndex >> 5; // / 32
    uint bit = laneIndex & 31; // % 32

    uint4 prefixMask = uint4(0, 0, 0, 0);

    // Lanes in earlier 32-bit words: keep whole mask
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        if (i < word)
        {
            prefixMask[i] = mask[i];
        }
        else if (i == word)
        {
            // Only keep bits below our bit in this word
            uint lowerBitsMask = (bit == 0) ? 0u : ((1u << bit) - 1u);
            prefixMask[i] = mask[i] & lowerBitsMask;
        }
        else
        {
            prefixMask[i] = 0;
        }
    }

    return VsmCountBits128(prefixMask);
}

// The lowest lane set in m (some lane must be).
uint VsmFirstLaneFromMask(uint4 m)
{
    int b = firstbitlow(m.x);
    if (b >= 0)
        return (uint) b;

    b = firstbitlow(m.y);
    if (b >= 0)
        return 32u + (uint) b;

    b = firstbitlow(m.z);
    if (b >= 0)
        return 64u + (uint) b;

    b = firstbitlow(m.w);
    return 96u + (uint) b;
}

// The lanes that hold the same value as this one, as WaveMatch gives them. Every lane of the wave that is active must call it.
// In SPIR-V, WaveMatch needs VK_EXT_shader_subgroup_partitioned (or NVIDIA's), which not every GPU has. The loop needs only
// shader model 6.0's wave operations: each round answers the lanes that share the first remaining lane's value.
// Helper lanes are never in the mask, as with WaveMatch in D3D12: a lane elected from it can write.
uint4 VsmLanesWithSameValue(uint value)
{
#ifdef __spirv__
    [loop]
    for (;;)
    {
        const bool same = WaveReadLaneFirst(value) == value;
#if __SHADER_TARGET_STAGE == __SHADER_STAGE_PIXEL
        const uint4 lanes = WaveActiveBallot(same && !IsHelperLane());
#else
        const uint4 lanes = WaveActiveBallot(same);
#endif
        if (same)
        {
            return lanes;
        }
    }
#else
    return WaveMatch(value);
#endif
}

#endif // VSM_WAVE_HLSLI
