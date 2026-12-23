// SPDX-License-Identifier: MIT
// Pitch-class chord recognition for Harmonic Link. No allocation or locks.
#pragma once
#include <cstdint>
#include <cstddef>
#include <array>

namespace harmony {
constexpr int pc(int k) { return (k%12+12)%12; }
template<class... N> constexpr uint16_t tones(N... n) {
    return uint16_t(((1u << pc(n)) | ...));
}
constexpr uint16_t rotate(uint16_t mask,int root) {
    return uint16_t(((mask<<root)|(mask>>(12-root)))&4095u);
}
inline int count(uint16_t m) { return __builtin_popcount(unsigned(m)); }
struct Shape { const char* label; uint16_t mask; unsigned priority; };
// Pitch classes rather than voicing order. Common diatonic chords first;
// equivalent pitch sets are NOT claimed to have a uniquely identifiable root.
// A few common omitted-fifth voicings share the corresponding full name.
inline constexpr Shape shapes[] = {
    {"",0,99},
    {"NOTE",tones(0),0},
    {"5",tones(0,7),1},
    {"MAJ",tones(0,4,7),0}, {"MIN",tones(0,3,7),0},
    {"DIM",tones(0,3,6),1}, {"AUG",tones(0,4,8),1},
    {"SUS2",tones(0,2,7),1}, {"SUS4",tones(0,5,7),1},
    {"7",tones(0,4,7,10),0}, {"MAJ7",tones(0,4,7,11),0},
    {"MIN7",tones(0,3,7,10),0}, {"M7B5",tones(0,3,6,10),0},
    {"DIM7",tones(0,3,6,9),0}, {"MMAJ7",tones(0,3,7,11),1},
    {"6",tones(0,4,7,9),2}, {"MIN6",tones(0,3,7,9),2},
    {"ADD9",tones(0,2,4,7),1}, {"MADD9",tones(0,2,3,7),1},
    {"ADD11",tones(0,4,5,7),2}, {"MADD11",tones(0,3,5,7),2},
    {"69",tones(0,2,4,7,9),2}, {"M69",tones(0,2,3,7,9),2},
    {"9",tones(0,2,4,7,10),0}, {"MAJ9",tones(0,2,4,7,11),0},
    {"MIN9",tones(0,2,3,7,10),0}, {"MMAJ9",tones(0,2,3,7,11),1},
    {"11",tones(0,2,4,5,7,10),1}, {"MAJ11",tones(0,2,4,5,7,11),1},
    {"MIN11",tones(0,2,3,5,7,10),1},
    {"13",tones(0,2,4,5,7,9,10),1},
    {"MAJ13",tones(0,2,4,5,7,9,11),1},
    {"MIN13",tones(0,2,3,5,7,9,10),1},
    {"13",tones(0,2,4,7,9,10),1},
    {"MAJ13",tones(0,2,4,7,9,11),1},
    {"MIN13",tones(0,2,3,7,9,10),1},
    {"7SUS4",tones(0,5,7,10),1}, {"7SUS2",tones(0,2,7,10),1},
    {"9SUS4",tones(0,2,5,7,10),1},
    {"MAJ7#5",tones(0,4,8,11),2}, {"7#5",tones(0,4,8,10),2},
    {"7B5",tones(0,4,6,10),2}, {"MAJ7#11",tones(0,4,6,7,11),2},
    {"7B9",tones(0,1,4,7,10),1}, {"7#9",tones(0,3,4,7,10),1},
    {"7#11",tones(0,4,6,7,10),1}, {"7B13",tones(0,4,7,8,10),1},
    {"9#11",tones(0,2,4,6,7,10),1}, {"MAJ9#11",tones(0,2,4,6,7,11),1},
    {"7B9#5",tones(0,1,4,8,10),2}, {"7#9#5",tones(0,3,4,8,10),2},
    {"7B9B5",tones(0,1,4,6,10),2}, {"7#9B5",tones(0,3,4,6,10),2},
    {"M9B5",tones(0,2,3,6,10),2}, {"M7B9B5",tones(0,1,3,6,10),2},
    {"7",tones(0,4,10),3}, {"MAJ7",tones(0,4,11),3},
    {"MIN7",tones(0,3,10),3}, {"MMAJ7",tones(0,3,11),3},
    {"9",tones(0,2,4,10),3}, {"MAJ9",tones(0,2,4,11),3},
    {"MIN9",tones(0,2,3,10),3}, {"MIN11",tones(0,2,3,5,10),3},
    {"13",tones(0,4,9,10),3}, {"13",tones(0,2,4,9,10),3},
    {"MAJ13",tones(0,4,9,11),3}, {"MAJ13",tones(0,2,4,9,11),3},
    {"MIN13",tones(0,3,9,10),3},
    {"7B9",tones(0,1,4,10),3}, {"7#9",tones(0,3,4,10),3},
    {"7#11",tones(0,4,6,10),3},
    {"MAJ7#11",tones(0,4,6,11),3},
    {"ADD9",tones(0,2,4),3}, {"MADD9",tones(0,2,3),3},
    {"6",tones(0,4,9),3}, {"MIN6",tones(0,3,9),3},
    {"7SUS4",tones(0,5,10),3},
    {"9SUS4",tones(0,2,5,10),3},
    {"11",tones(0,2,5,7,10),4}
};
inline constexpr int shape_count=int(sizeof(shapes)/sizeof(shapes[0]));
static_assert(shape_count<128,"7-bit shape ID");
struct Result { int root=-1; uint8_t type=0; bool uncertain=false; };
inline const char* label(unsigned type) { return type<unsigned(shape_count)?shapes[type].label:""; }

// Precompute every exact shape/root combination. Full shapes are stronger
// evidence than optional omitted-fifth alternatives; within the same tier,
// track every candidate root. All lookup data is fixed at compile time.
struct Lookup { uint16_t roots=0; uint8_t tier=2; std::array<uint8_t,12> types{}; };
constexpr auto make_lookup() {
    std::array<Lookup,4096> table{};
    for(int i=1;i<shape_count;i++) {
        const unsigned tier=shapes[i].priority>=3?1:0;
        for(int r=0;r<12;r++) {
            auto& item=table[rotate(shapes[i].mask,r)];
            if(tier>item.tier)continue;
            if(tier<item.tier){item=Lookup{};item.tier=uint8_t(tier);}
            item.roots|=uint16_t(1<<r);
            const int old=item.types[r];
            if(!old||shapes[i].priority<shapes[old].priority)item.types[r]=uint8_t(i);
        }
    }
    return table;
}
inline constexpr auto lookup=make_lookup();
inline uint16_t exact_roots(uint16_t mask) {return lookup[mask&4095].roots;}
inline Result recognise(uint16_t mask,int bass,uint16_t previous_mask=0,int previous_root=-1,bool release_only=false) {
    if(!mask)return {};
    const int b=pc(bass), distinct=count(mask);
    int best=-10000;
    uint16_t candidates=0;
    Result result;
    // If the same pitch set is revoiced, keep its previous interpretation
    // wherever possible. Otherwise bass is only a tie breaker; it cannot
    // displace a unique exact candidate.
    const auto& matches=lookup[mask&4095];
    candidates=matches.roots;
    for(int r=0;r<12;r++) if(candidates&(1<<r)) {
        const auto i=matches.types[r];
        const int score=(mask==previous_mask&&r==previous_root?1000:0)
            +(r==b?100:0)-int(shapes[i].priority)*10;
        if(score>best){best=score;result={r,i,false};}
    }
    if(candidates) {
        result.uncertain=count(candidates)>1;
        // A release may leave just an ambiguous fragment of the original
        // chord. Keep the earlier root if that root is a valid candidate.
        if(release_only&&result.uncertain&&previous_root>=0&&
           (candidates&(1<<previous_root))&&!(mask&~previous_mask)) {
            result.root=previous_root;result.type=matches.types[previous_root];
        }
        return result;
    }

    // Unknown sets: never claim a precise chord name, nor change the
    // follower's actual pitch-class mask. A voiced root of a strong
    // three-plus-note subset is more informative than bass alone. Use
    // only reasonably close fits; all other cases use contextual fallback.
    best=-10000;
    const auto consider=[&](uint16_t candidate) {
        if(count(candidate)<3)return;
        const auto& hit=lookup[candidate];
        if(!hit.roots)return;
        const int extra=distinct-count(candidate);
        for(int r=0;r<12;r++) if(hit.roots&(1<<r)) {
            const auto& sh=shapes[hit.types[r]];
            const int score=30*count(candidate)-12*extra-3*int(sh.priority)
                +(r==previous_root?3:0)+(r==b?2:0);
            if(score>best){best=score;result={r,0,true};}
        }
    };
    for(int a=0;a<12;a++) if(mask&(1<<a)) {
        const uint16_t one=uint16_t(mask&~(1<<a));consider(one);
        for(int b=a+1;b<12;b++) if(one&(1<<b))consider(uint16_t(one&~(1<<b)));
    }
    if(release_only&&previous_root>=0&&distinct>=2&&!(mask&~previous_mask))
        return {previous_root,0,true};
    if(result.root>=0)return result;
    const int fallback=previous_root>=0&&(mask&(1<<previous_root))?previous_root:b;
    return {fallback,0,true};
}
} // namespace harmony
