// SPDX-License-Identifier: MIT
// Harmonic Link 0.4: a multi-track Melodee MIDI FX experiment.
#include "midi_fx.h"
#include "chord_recognition.h"
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <unistd.h>

namespace {
const char* const names[] {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
void mode_text(float v, char* out, size_t n) { std::snprintf(out,n,"%s",v>0.5f?"Master":"Follow"); }
void ref_text(float v, char* out, size_t n) { std::snprintf(out,n,"%s",names[int(std::clamp(v,0.f,11.f))]); }
void oct_text(float v, char* out, size_t n) { std::snprintf(out,n,"%d",int(v)); }
static_assert(__atomic_always_lock_free(sizeof(uint64_t),nullptr), "64-bit lock-free state required");
constexpr unsigned MaxChanges=512;
struct Snapshot {
    uint64_t stamp=0, beat=0, frames=0, playing=0, initial=0, final=0, count=0;
    uint64_t changes[MaxChanges] {};
};
struct Bus {
    alignas(8) uint64_t sequence=0, owner=0;
    Snapshot data {};
};
Bus local_bus {};
uint64_t now_ms() {
    timespec t {};
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return 0;
    return uint64_t(t.tv_sec)*1000 + uint64_t(t.tv_nsec)/1000000;
}
uint64_t bits(double x) { uint64_t b; std::memcpy(&b,&x,8); return b; }
double number(uint64_t b) { double x; std::memcpy(&x,&b,8); return x; }
uint64_t load(const uint64_t* p) { return __atomic_load_n(p,__ATOMIC_SEQ_CST); }
void store(uint64_t* p,uint64_t v) { __atomic_store_n(p,v,__ATOMIC_SEQ_CST); }
struct Chord {
    uint16_t mask=0;
    int root=-1, bass=-1;
    uint8_t type=0;
    bool uncertain=false;
    uint64_t pack() const {
        return uint64_t(mask)|(uint64_t(root+1)<<12)|(uint64_t(bass+1)<<16)|
            (uint64_t(type)<<24)|(uint64_t(uncertain)<<31);
    }
    static Chord unpack(uint64_t v) {
        return {uint16_t(v&4095),int((v>>12)&15)-1,int((v>>16)&255)-1,
            uint8_t((v>>24)&127),bool((v>>31)&1)};
    }
};
using harmony::pc;
int wrap(int k){while(k<0)k+=12;while(k>127)k-=12;return k;}
// If exactly one familiar triad includes all new attacks and is contained
// in the physically held pitches, a tied common tone can complete it.
uint16_t unique_triad(uint16_t attacks,uint16_t all) {
    constexpr uint16_t triads[]={0x091,0x089,0x049,0x111,0x085,0x0A1};
    uint16_t found=0;
    for(auto shape:triads) for(int root=0;root<12;root++) {
        auto mask=harmony::rotate(shape,root);
        if((mask&attacks)!=attacks||(mask&all)!=mask)continue;
        if(found&&found!=mask)return 0;
        found=mask;
    }
    return found;
}
void harmony_text(float v,char* out,size_t n) {
    static const char* const modes[]={"Root","Chord","Smooth"};
    std::snprintf(out,n,"%s",modes[int(std::clamp(v,0.f,2.f))]);
}
// One producer, multiple readers. Publish a complete frame-ordered snapshot
// using a sequence counter. Readers never spin or wait on the real-time thread.
struct Link {
    Bus* bus=&local_bus;
    bool mapped=false, wrote=false;
    uint64_t owner=(uint64_t(getpid())<<32)^uint64_t(reinterpret_cast<uintptr_t>(this));
    Link(){
        char path[128];std::snprintf(path,sizeof(path),"/tmp/harmonic_link_v04_%lu.state",(unsigned long)getuid());
        int fd=open(path,O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK,0600);
        if(fd<0)return;
        struct stat st {};
        if(!fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_uid==getuid()&&(st.st_mode&077)==0&&!flock(fd,LOCK_EX)){
            if(st.st_size==sizeof(Bus)||(st.st_size==0&&!ftruncate(fd,sizeof(Bus)))){
                void* p=mmap(nullptr,sizeof(Bus),PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
                if(p!=MAP_FAILED){bus=static_cast<Bus*>(p);mapped=true;}
            }
            flock(fd,LOCK_UN);
        }
        close(fd);
    }
    ~Link(){clear();if(mapped)munmap(bus,sizeof(Bus));}
    void publish(const Snapshot& s){
        uint64_t seq=load(&bus->sequence);
        if(seq&1)++seq; // recover an interrupted writer
        store(&bus->sequence,seq+1);
        store(&bus->owner,owner);
        auto& d=bus->data;
        store(&d.stamp,s.stamp);store(&d.beat,s.beat);store(&d.frames,s.frames);
        store(&d.playing,s.playing);store(&d.initial,s.initial);store(&d.final,s.final);
        store(&d.count,s.count);
        for(unsigned i=0;i<s.count;i++)store(&d.changes[i],s.changes[i]);
        store(&bus->sequence,seq+2);wrote=true;
    }
    void clear(){if(wrote&&load(&bus->owner)==owner)publish(Snapshot{});wrote=false;}
    bool read(Snapshot& s) const {
        auto a=load(&bus->sequence);
        if(a&1)return false;
        const auto& d=bus->data;
        s.stamp=load(&d.stamp);s.beat=load(&d.beat);s.frames=load(&d.frames);
        s.playing=load(&d.playing);s.initial=load(&d.initial);s.final=load(&d.final);
        s.count=std::min<uint64_t>(MaxChanges,load(&d.count));
        for(unsigned i=0;i<s.count;i++)s.changes[i]=load(&d.changes[i]);
        const auto now=now_ms();
        return a==load(&bus->sequence)&&s.stamp&&s.stamp<=now&&now-s.stamp<=2000;
    }
};

using Kind=Event::Kind;
bool matches(const Event& end,const Event& on) {
    return (end.port<0 || end.port==on.port) && (end.channel<0 || end.channel==on.channel) &&
           (end.key<0 || end.key==on.key) && (end.id<0 || on.id<0 || end.id==on.id);
}
struct HarmonicLink final : Effect {
    Link link;
    int active_mode=-1;
    Chord master;
    Snapshot publishing {}, reading {};
    bool have_read=false, exact=false, attempted=false;
    Transport block_transport {};
    uint32_t block_frames=0;
    int last_in=-1,last_out=-1,last_algorithm=-1;
    std::atomic<int> shown_sync {0};
    std::atomic<uint64_t> shown_chord {0};
    bool dirty=false, needs_reset=false, was_playing=false;
    // Track actual voices (including overlapping instances of the same key).
    // A complete new attack group takes precedence over older chord tails.
    struct HeldVoice { Event in; uint64_t group; bool eligible; };
    std::array<HeldVoice,512> held {};
    unsigned held_count=0;
    uint64_t group=1;
    std::atomic<uint64_t> harmony_until {0}, octave_until {0};
    struct Active { Event in; int key; bool owed; };
    std::array<Active,512> sounding {};
    unsigned count=0;
    uint32_t frame=0;
    

    void clear_held() { held_count=0; group=1; dirty=false; }
    void hold(const Event& e) {
        // CLAP IDs distinguish repeated notes. A repeated identical explicit
        // ID is a replacement; MIDI notes without IDs are tracked separately.
        if(e.id>=0) for(unsigned i=0;i<held_count;i++) {
            if(held[i].in.id==e.id && matches(e,held[i].in)) {
                held[i].group=group; held[i].eligible=true; dirty=true; return;
            }
        }
        if(held_count==held.size())return;
        Event in=e;in.raw=nullptr;
        held[held_count++]={in,group,true};dirty=true;
    }
    void release(const Event& e) {
        // MIDI NOTE_OFF without a note ID releases one matching attack
        // (oldest first). CLAP wildcard/choke/all-off can release many.
        const bool one=e.kind==Kind::Off && e.id<0 && e.key>=0 &&
            e.port>=0 && e.channel>=0;
        if(one) {
            unsigned oldest=held_count;
            for(unsigned i=0;i<held_count;i++) if(matches(e,held[i].in) &&
                (oldest==held_count || held[i].group<held[oldest].group)) oldest=i;
            if(oldest<held_count) {held[oldest]=held[--held_count];dirty=true;}
        } else for(unsigned i=held_count;i-- > 0;) {
            auto& in=held[i].in;
            bool matched=e.kind==Kind::AllOff ?
                (e.port<0 || e.port==in.port) && (e.channel<0 || e.channel==in.channel) : matches(e,in);
            if(matched){held[i]=held[--held_count];dirty=true;}
        }
    }
    Chord collect(bool eligible_only,bool newest_only=false) const {
        Chord c;
        for(unsigned i=0;i<held_count;i++) {
            auto& voice=held[i];
            if((eligible_only&&!voice.eligible) || (newest_only && voice.group!=group))continue;
            int k=voice.in.key;
            if(c.bass<0||k<c.bass)c.bass=k;
            c.mask|=uint16_t(1<<pc(k));
        }
        return c;
    }
    bool end_note(Out& out,uint32_t at,unsigned n) {
        auto& a=sounding[n];
        Event e=a.in; e.kind=Kind::Off; e.at=at; e.key=int16_t(a.key); e.velocity=0; e.raw=nullptr;
        if (!out.send(e)) { a.owed=true; return false; }
        sounding[n]=sounding[--count]; return true;
    }
    void end_all(Out& out,uint32_t at) {
        for(unsigned n=count;n-- > 0;) end_note(out,at,n);
    }
    void sync(Out& out,uint32_t at) {
        const int mode=value(0)>0.5f?1:0;
        if (active_mode!=mode || needs_reset) {
            end_all(out,at); clear_held();
            master={}; link.clear(); last_in=last_out=-1; publishing.initial=0;
            active_mode=mode; needs_reset=false;
        }
        for (unsigned n=count;n-- > 0;) if(sounding[n].owed) end_note(out,at,n);
    }
    void begin_block(uint32_t frames) override {
        block_frames=frames; frame=0; publishing={}; publishing.initial=master.pack();
        have_read=exact=attempted=false;
    }
    void publish_group() {
        if(active_mode!=1 || !dirty) return;
        // All events at this exact sample frame have arrived. If at
        // least three distinct pitches attack together, treat them as
        // the new chord, not a union with older overlapping notes.
        const Chord attack=collect(false,true);
        const unsigned attacks=__builtin_popcount(unsigned(attack.mask));
        unsigned attack_voices=0;
        for(unsigned i=0;i<held_count;i++)if(held[i].group==group)++attack_voices;
        const bool power=attacks==2&&harmony::exact_roots(attack.mask);
        if(attacks>=3 || (power&&attack_voices>=3)) {
            for(unsigned i=0;i<held_count;i++)held[i].eligible=held[i].group==group;
        } else if(attacks==2) {
            // A new two-note attack may be a chord with a tied common
            // tone. Only choose a triad if it is unambiguous and the
            // current sounding set is not already a recognized chord.
            auto active=collect(true);
            if(!harmony::exact_roots(active.mask)) {
                const auto candidate=unique_triad(attack.mask,active.mask);
                if(candidate) for(unsigned i=0;i<held_count;i++) {
                    auto& v=held[i];
                    v.eligible=v.eligible && (candidate&(1<<pc(v.in.key)));
                }
                else if(power)for(unsigned i=0;i<held_count;i++)
                    held[i].eligible=held[i].group==group;
            }
        }
        Chord c=collect(true);
        // If the newer chord has completely released, track whatever
        // remains sounding; latch the last harmony only in a true rest.
        if(c.bass<0 && held_count) {
            for(unsigned i=0;i<held_count;i++)held[i].eligible=true;
            c=collect(true);
        }
        dirty=false;++group;
        if(c.bass<0)return;
        const auto recognised=harmony::recognise(c.mask,c.bass,master.mask,master.root,attacks==0);
        c.root=recognised.root;c.type=recognised.type;c.uncertain=recognised.uncertain;
        if(c.pack()==master.pack())return;
        master=c;
        uint64_t change=(uint64_t(frame)<<32)|c.pack();
        if(publishing.count<MaxChanges)publishing.changes[publishing.count++]=change;
        else publishing.changes[MaxChanges-1]=change;
    }
    Chord chord_at(uint32_t at) {
        if(!attempted){
            attempted=true;have_read=link.read(reading);
            // The CLAP steady_time is explicitly allowed to differ between instances.
            // Compare the shared transport position and block length instead.
            exact=have_read && block_transport.playing && reading.playing &&
                reading.frames==block_frames &&
                std::fabs(number(reading.beat)-block_transport.beats)<=std::max(1e-9,block_transport.tempo/(60*rate)*0.25);
        }
        if(!have_read)return {};
        if(!exact)return Chord::unpack(reading.final);
        uint64_t chord=reading.initial;
        for(unsigned i=0;i<reading.count;i++){
            if((reading.changes[i]>>32)>at)break;
            chord=reading.changes[i]&0xffffffffu;
        }
        return Chord::unpack(chord);
    }
    int map_key(int k,Chord chord) {
        int algorithm=int(value(3));
        if(algorithm!=last_algorithm){last_in=last_out=-1;last_algorithm=algorithm;}
        int octave=12*int(value(2));
        int key=wrap(k+octave);
        if(chord.mask && chord.root>=0){
            if(algorithm==0){
                int shift=(chord.root-int(value(1))+12)%12;
                if(shift>6)shift-=12;
                key=wrap(k+shift+octave);
            }else{
                // Chord: closest chord tone to original pitch.
                // Smooth: balance the original register with the previous
                // melodic interval, preferring common tones on repeated notes.
                int target=key,best=1000000;
                for(int p=std::max(0,target-12);p<=std::min(127,target+12);p++){
                    if(!(chord.mask&(1<<pc(p))))continue;
                    int cost=3*std::abs(p-target);
                    if(algorithm==2&&last_out>=0){
                        int interval=std::clamp(k-last_in,-12,12);
                        int intended=std::clamp(last_out+interval,0,127);
                        cost=2*std::abs(p-target)+4*std::abs(p-intended)+std::abs(p-last_out);
                        if(k==last_in&&p==last_out)cost-=3;
                    }
                    // Deterministic lower-note tie break.
                    if(cost<best){best=cost;key=p;}
                }
            }
        }
        last_in=k;last_out=key;return key;
    }
    void run(Out& out,uint32_t until) override {
        sync(out,frame);
        if(until>frame)publish_group();
        frame=until;
    }
    void transport(Out& out,uint32_t at,const Transport& t) override {
        if(at==0)block_transport=t;
        sync(out,at);
        if(was_playing&&!t.playing){
            end_all(out,at);clear_held();last_in=last_out=-1;
            if(active_mode==1){master={};link.clear();publishing.initial=0;publishing.count=0;}
        }
        was_playing=t.playing;
    }
    void event(Out& out,const Event& e) override {
        sync(out,e.at);
        const bool on=e.kind==Kind::On, off=e.kind==Kind::Off || e.kind==Kind::Choke;
        if(active_mode==1) {
            if(on && e.channel>=0 && e.channel<16 && e.key>=0 && e.key<128) {
                hold(e);
            } else if(off || e.kind==Kind::AllOff) {
                release(e);
            }
        }
        if(on && e.key>=0 && e.key<128 && e.channel>=0 && e.channel<16) {
            int key=e.key;
            if(active_mode==0) key=map_key(e.key,chord_at(e.at));
            // The host plays one note per key: retire an existing output on
            // that key (or an earlier attack of this same source note).
            bool room=true;
            for(unsigned n=count;n-- > 0;) {
                auto& a=sounding[n];
                const bool same_key=a.in.port==e.port && a.in.channel==e.channel && a.key==key;
                if(matches(e,a.in) || (same_key && (active_mode==0 || e.id<0 || a.in.id<0)))
                    if(!end_note(out,e.at,n)) room=false;
            }
            if(!room || count==sounding.size()) return;
            Event note=e;
            if(key!=e.key) { note.key=int16_t(key); note.raw=nullptr; }
            if(out.send(note)) { Event in=e; in.raw=nullptr; sounding[count++]={in,key,false}; }
        } else if(off || e.kind==Kind::AllOff) {
            for(unsigned n=count;n-- > 0;) {
                const auto& a=sounding[n];
                if(e.kind==Kind::AllOff ? (e.channel<0 || a.in.channel==e.channel) : matches(e,a.in))
                    end_note(out,e.at,n);
            }
            if(e.kind==Kind::AllOff) out.send(e);
            // Unknown ends aren't sent: an untranslated off could kill a
            // different transposed note already using that pitch.
        } else out.send(e);
    }
    void end_block(uint32_t frames) override {
        publish_group();
        if(active_mode==1){
            publishing.stamp=now_ms();publishing.playing=block_transport.playing;
            publishing.beat=bits(block_transport.beats);publishing.frames=frames;
            publishing.final=master.pack();link.publish(publishing);
            shown_chord.store(master.pack(),std::memory_order_relaxed);shown_sync.store(0);
        }else{
            auto c=chord_at(frames?frames-1:0);
            shown_chord.store(c.pack(),std::memory_order_relaxed);
            shown_sync.store(have_read?(exact?1:2):0);
        }
        frame=0;
    }
    void reset() override { needs_reset=true;was_playing=false;frame=0;link.clear();shown_chord.store(0);shown_sync.store(0);last_in=last_out=-1; }
    void knobs(int out[3],bool shift) const override {
        out[0]=0;
        bool master_mode=value(0)>0.5f;
        out[1]=master_mode?-1:(shift && int(value(3))==0?1:3);
        out[2]=master_mode?-1:2;
    }
    bool input(const sample_screen_input_t* in,bool& changed) override {
        int k[3];knobs(k,in->shift!=0);
        int index=0;
        for(int j=0;j<3;j++)if(k[j]>=0&&k[j]==focus)index=j;
        focus=k[index];
        if(in->kind==SAMPLE_SCREEN_STEP){
            int next=std::clamp(index+in->value,0,2);
            if(k[next]>=0)focus=k[next];
            if(focus==2||focus==3)value_changed(focus);
            changed=false;return true;
        }
        return Effect::input(in,changed);
    }
    void value_changed(int n) override {
        if(value(0)>0.5f)return;
        if(n==3)harmony_until.store(now_ms()+1500,std::memory_order_relaxed);
        if(n==2)octave_until.store(now_ms()+1500,std::memory_order_relaxed);
    }
    unsigned flash() const {
        if(value(0)>0.5f)return 0;
        const uint64_t now=now_ms();
        return (now<harmony_until.load(std::memory_order_relaxed)?1u:0u) |
               (now<octave_until.load(std::memory_order_relaxed)?2u:0u);
    }
    void knob_label(int n,char* out,size_t size) const override {
        const unsigned active=flash();
        if(n==3&&(active&1))harmony_text(value(n),out,size);
        else if(n==2&&(active&2))std::snprintf(out,size,"%+d",int(value(n)));
        else std::snprintf(out,size,"%s",info.params[n].label);
    }
    void heading(char* out,size_t size) const override {
        if(value(0)>0.5f)mode_text(value(0),out,size);
        else if(focus==2||focus==3)mode_text(value(0),out,size);
        else if(focus==1&&int(value(3))!=0)mode_text(value(0),out,size);
        else Effect::heading(out,size);
    }
    std::array<uint64_t,4> picture_state() const override {
        return {shown_chord.load(std::memory_order_relaxed),uint64_t(shown_sync.load()),uint64_t(link.mapped),
                uint64_t(value(0)*10+value(3)) | (uint64_t(flash())<<8) | (uint64_t(int(value(2))+2)<<12) |
                (uint64_t(int(value(1)))<<16)};
    }
    void conductor(Canvas& g,int cx,int cy,uint32_t colour) const {
        // Original 17 x 15 pixel silhouette, drawn at 2x scale.
        static const char* art[]={
            "......HHH........",
            ".....HSSSH.......",
            ".....HSSSH.......",
            "......SSS........",
            "....JJWJJJ.......",
            "...JJJWJJJ...B...",
            "..JJ.JWJ.JJ.B....",
            "..J..JJJ..SS.....",
            ".....JJJ.........",
            "....JJJJJ........",
            "....JJ.JJ........",
            "....JJ.JJ........",
            "....JJ.JJ........",
            "...JJJ.JJJ.......",
            "................."};
        for(int y=0;y<15;y++)for(int x=0;x<17;x++){
            char p=art[y][x];if(p=='.')continue;
            uint32_t c=p=='S'?0xd7aa81:p=='W'?0xf4eee1:p=='B'?0xffe5a2:p=='H'?0x84634d:colour;
            g.fill(cx-17+x*2,cy+y*2,2,2,c);
        }
    }
    void picture(Canvas& g,int x,int y,int w,int h,uint32_t colour) const override {
        if(h<14)return;
        const bool master_mode=value(0)>0.5f;
        const auto chord=Chord::unpack(shown_chord.load(std::memory_order_relaxed));
        const bool icon=master_mode&&h>=31&&w>=165;
        int tx=x+w/2+(icon?15:0);
        if(icon)conductor(g,x+w/6,y+(h-30)/2,colour);
        char line[32];
        if(chord.root>=0) {
            if(chord.type)std::snprintf(line,sizeof(line),"%s %s%s",names[chord.root],harmony::label(chord.type),chord.uncertain?"?":"");
            else std::snprintf(line,sizeof(line),"ROOT %s%s",names[chord.root],chord.uncertain?"?":"");
            if(icon&&text_width(line)>w*2/3-12)std::snprintf(line,sizeof(line),"ROOT %s%s",names[chord.root],chord.uncertain?"?":"");
        }
        else std::snprintf(line,sizeof(line),"%s",master_mode?"PLAY CHORD":"WAITING");
        g.print(tx-text_width(line)/2,y+std::max(0,(h-14)/2-(h>=34?9:0)),line,chord.root>=0?colour:dim);
        if(h>=34){
            const int sync=shown_sync.load();
            const char* state=master_mode?(link.mapped?"MASTER ON":"LOCAL LINK"):sync==1?"SYNC":sync==2?"LATEST":"NO LINK";
            g.print(tx-text_width(state)/2,y+(h-14)/2+10,state,dim);
        }
    }

};
}
const Info info {"Harmonic Link","music.yourmind.harmonic-link",0x594D484C,"Frame-timed chord link and MIDI harmonisation",4,
    {{"Mode","MODE",0,1,0,true,mode_text},{"Reference","REF",0,11,0,true,ref_text},{"Octave","OCT", -2,2,0,true,oct_text},{"Harmony","HARM",0,2,1,true,harmony_text}}};
Effect* make_effect() { return new HarmonicLink; }
