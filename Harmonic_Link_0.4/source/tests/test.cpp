#include <clap/clap.h>
#include <sample_screen.h>
#include "../src/chord_recognition.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include <array>
#include <chrono>
#include <thread>
#include <dlfcn.h>
#include <sys/wait.h>
#include <unistd.h>

struct Event {
    union { clap_event_header_t h; clap_event_note_t note; clap_event_param_value_t param; clap_event_midi_t midi; };
    Event():note{}{}
};
Event note(bool on,int k,int t=0,int id=-1,double v=.75) {
    Event e; e.note.header={sizeof(clap_event_note_t),uint32_t(t),CLAP_CORE_EVENT_SPACE_ID,uint16_t(on?CLAP_EVENT_NOTE_ON:CLAP_EVENT_NOTE_OFF),0};
    e.note.key=k;e.note.channel=0;e.note.port_index=0;e.note.note_id=id;e.note.velocity=v;return e;
}
Event param(int id,double v) {
    Event e; e.param={};e.param.header={sizeof(clap_event_param_value_t),0,CLAP_CORE_EVENT_SPACE_ID,CLAP_EVENT_PARAM_VALUE,0};
    e.param.param_id=id;e.param.note_id=-1;e.param.port_index=-1;e.param.channel=-1;e.param.key=-1;e.param.value=v;return e;
}
Event alloff() {
    Event e;e.midi={};e.midi.header={sizeof(clap_event_midi_t),0,CLAP_CORE_EVENT_SPACE_ID,CLAP_EVENT_MIDI,0};
    e.midi.data[0]=0xb0;e.midi.data[1]=123;return e;
}
struct Events {
    std::vector<Event> in,out;
    clap_input_events_t input {this,[](const clap_input_events_t* l)->uint32_t{return static_cast<Events*>(l->ctx)->in.size();},
        [](const clap_input_events_t* l,uint32_t i)->const clap_event_header_t*{return &static_cast<Events*>(l->ctx)->in.at(i).h;}};
    clap_output_events_t output{this,[](const clap_output_events_t* l,const clap_event_header_t* h)->bool{
        auto& o=static_cast<Events*>(l->ctx)->out; assert(h->size<=sizeof(Event)); Event e;std::memcpy(static_cast<void*>(&e),h,h->size);
        assert(o.empty() || o.back().h.time<=e.h.time);o.push_back(e);return true;}};
};
const clap_host_t host {CLAP_VERSION_INIT,nullptr,"Test","Test","","1.0",
    [](const clap_host_t*,const char*)->const void*{return nullptr;},[](const clap_host_t*){},[](const clap_host_t*){},[](const clap_host_t*){}};
struct Plugin {
    const clap_plugin_t* p;
    explicit Plugin(const clap_plugin_factory_t* f) {
        p=f->create_plugin(f,&host,f->get_plugin_descriptor(f,0)->id);
        assert(p && p->init(p) && p->activate(p,48000,1,4096) && p->start_processing(p));
    }
    ~Plugin(){p->stop_processing(p);p->deactivate(p);p->destroy(p);}
    std::vector<Event> block(std::vector<Event> in={},bool playing=true,double beats=0) {
        Events e;e.in=in;clap_process_t pr{};pr.frames_count=128;pr.in_events=&e.input;pr.out_events=&e.output;
        clap_event_transport_t t{};t.flags=CLAP_TRANSPORT_HAS_TEMPO|CLAP_TRANSPORT_HAS_BEATS_TIMELINE|(playing?CLAP_TRANSPORT_IS_PLAYING:0);t.tempo=120;t.song_pos_beats=clap_beattime(beats*CLAP_BEATTIME_FACTOR);pr.transport=&t;
        assert(p->process(p,&pr)==CLAP_PROCESS_CONTINUE);return e.out;
    }
};
void want(const std::vector<Event>& e,int i,bool on,int key,int t=-1,int id=-2) {
    assert(i<int(e.size()));assert(e[i].h.type==(on?CLAP_EVENT_NOTE_ON:CLAP_EVENT_NOTE_OFF));assert(e[i].note.key==key);
    if(t>=0)assert(e[i].h.time==uint32_t(t));
    if(id!=-2)assert(e[i].note.note_id==id);
}
int main(int argc,char** argv) {
    assert(argc==2 || argc==3);
    void* lib=dlopen(argv[1],RTLD_LOCAL|RTLD_NOW);if(!lib){std::puts(dlerror());return 1;}
    auto* entry=static_cast<const clap_plugin_entry_t*>(dlsym(lib,"clap_entry"));assert(entry&&entry->init(argv[1]));
    auto* f=static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));assert(f&&f->get_plugin_count(f)==1);
    assert(!std::strcmp(f->get_plugin_descriptor(f,0)->features[0],CLAP_PLUGIN_FEATURE_NOTE_EFFECT));
    assert(!std::strcmp(f->get_plugin_descriptor(f,0)->version,"0.4.0"));
    if(argc==3) {
        Plugin c(f);
        auto result=c.block({param(3,0),note(true,36)});
        want(result,0,true,41);
        return 0;
    }
    // Validate the entire known dictionary across all 12 transpositions,
    // every possible bass pitch (all inversions) and octave placements.
    unsigned unique_tests=0, ambiguous_tests=0;
    for(int shape=1;shape<harmony::shape_count;shape++) {
        const auto mask=harmony::shapes[shape].mask;
        for(int root=0;root<12;root++) {
            const uint16_t transposed=harmony::rotate(mask,root);
            const auto candidates=harmony::exact_roots(transposed);
            for(int bass=0;bass<12;bass++)if(transposed&(1<<bass)) {
                const auto result=harmony::recognise(transposed,36+bass);
                assert(candidates&(1<<result.root));
                if(harmony::count(candidates)==1) {
                    assert(!result.uncertain);
                    if(candidates&(1<<root))assert(result.root==root);
                    ++unique_tests;
                } else {
                    assert(result.uncertain);
                    // Once an interpretation is established, revoicing it
                    // must not suddenly change its root.
                    auto stable=harmony::recognise(transposed,60+bass,transposed,result.root);
                    assert(stable.root==result.root);
                    ++ambiguous_tests;
                }
            }
        }
    }
    std::printf("PASS: %u unique and %u ambiguous dictionary inversion cases\n",unique_tests,ambiguous_tests);
    {
        Plugin m(f),b(f);
        auto* ports=static_cast<const clap_plugin_note_ports_t*>(m.p->get_extension(m.p,CLAP_EXT_NOTE_PORTS));
        assert(ports&&ports->count(m.p,true)==1&&ports->count(m.p,false)==1);
        auto* params=static_cast<const clap_plugin_params_t*>(m.p->get_extension(m.p,CLAP_EXT_PARAMS));assert(params&&params->count(m.p)==4);
        m.block({param(0,1)});
        auto chord=m.block({note(true,67),note(true,60),note(true,63)});assert(chord.size()==3);
        auto start=b.block({param(3,0),note(true,36,13,8)});want(start,0,true,36,13,8);
        assert(start[0].note.velocity==.75);
        // F minor, no premature root changes during releases.
        m.block({note(false,60),note(false,63),note(false,67),note(true,65),note(true,68),note(true,72)});
        auto end=b.block({note(false,36,31,8)});want(end,0,false,36,31,8);
        start=b.block({note(true,36,17,9)});want(start,0,true,41,17,9);
        m.block({note(false,65),note(false,68),note(false,72)});
        b.block({note(false,36,5,9)});
        start=b.block({note(true,38)});want(start,0,true,43);
        auto cleared=b.block({alloff()});want(cleared,0,false,43);assert(cleared[1].h.type==CLAP_EVENT_MIDI);
        start=b.block({param(2,-1),note(true,36)});want(start,0,true,29);
        b.p->reset(b.p);
        auto reset=b.block();want(reset,0,false,29);
        // A child process creates an independent instance and reads the
        // master's mapped chord word from the shared file.
        pid_t child=fork(); assert(child>=0);
        if(!child){
            execl(argv[0],argv[0],argv[1],"--child",static_cast<char*>(nullptr));
            _exit(127);
        }
        int status=0; assert(waitpid(child,&status,0)==child && WIFEXITED(status)&&WEXITSTATUS(status)==0);
        std::puts("PASS: cross-process follower");
        // Stop clears published data; follower falls back to no transposition.
        m.block({},false);
        b.block({param(2,0)},false);
        start=b.block({note(true,36)},false);want(start,0,true,36);
        auto* screen=static_cast<const sample_screen_t*>(m.p->get_extension(m.p,SAMPLE_SCREEN_CLAP));
        assert(screen);
        uint32_t ids[3];screen->controls(m.p,ids);assert(ids[0]==0&&ids[1]==SAMPLE_SCREEN_NO_CONTROL&&ids[2]==SAMPLE_SCREEN_NO_CONTROL);
        // Reference pitch D: master A maps D -> A by -5 semitones.
        m.block({note(true,69),note(true,72),note(true,76)});
        b.block({note(false,36),param(1,2)});
        start=b.block({note(true,38)});want(start,0,true,33);
        // A new chord starts exactly at frame 64. Earlier notes must use the
        // previous chord, equal and later frames must use the new chord.
        m.block({note(false,69),note(false,72),note(false,76),note(true,60),note(true,64),note(true,67)},true,3);
        b.block({alloff(),param(1,0),param(3,0)},true,3);
        m.block({note(false,60,64),note(false,64,64),note(false,67,64),note(true,65,64),note(true,69,64),note(true,72,64)},true,4);
        start=b.block({note(true,36,63,30),note(false,36,64,30),note(true,36,64,31),note(false,36,65,31),note(true,36,65,32)},true,4);
        want(start,0,true,36,63,30);want(start,1,false,36,64,30);
        want(start,2,true,41,64,31);want(start,3,false,41,65,31);want(start,4,true,41,65,32);
        // Major / minor are different masks; inverted C major still has C root.
        m.block({alloff(),note(true,52),note(true,55),note(true,60)},true,5);
        b.block({alloff(),param(3,1)},true,5);
        start=b.block({note(true,64,8)},true,5);want(start,0,true,64,8);
        m.block({alloff(),note(true,51),note(true,55),note(true,60)},true,6);
        start=b.block({note(false,64),note(true,64,8)},true,6);want(start,1,true,63,8);
        // Root mode recognises C even when E is the lowest played pitch.
        m.block({alloff(),note(true,52),note(true,55),note(true,60)},true,7);
        start=b.block({alloff(),param(3,0),note(true,36,12)},true,7);want(start,int(start.size())-1,true,36,12);
        // Smooth retains G across C major to G major when the input repeats.
        b.block({alloff(),param(3,2),note(true,67)},true,7);
        m.block({alloff(),note(true,55),note(true,59),note(true,62)},true,8);
        start=b.block({note(false,67),note(true,67,10)},true,8);want(start,1,true,67,10);
        // Second follower independently reads the same full timeline.
        Plugin another(f);
        start=another.block({note(true,68,25)},true,8);want(start,0,true,67,25);
        // Follower-before-master falls back to the last chord, never waits.
        start=another.block({note(false,68),note(true,68,25)},true,9);want(start,1,true,67,25);
        // Fully overlapping chords: C major is still held when F minor
        // attacks, then old notes are released later. No forced gap.
        m.block({alloff(),note(true,60,0,101),note(true,64,0,102),note(true,67,0,103)},true,10);
        b.block({alloff(),param(3,0),param(2,0)},true,10);
        m.block({note(true,65,37,104),note(true,68,37,105),note(true,72,37,106),
                 note(false,60,89,101),note(false,64,89,102),note(false,67,89,103)},true,10.125);
        start=b.block({note(true,36,36,110),note(false,36,37,110),note(true,36,37,111),
                       note(false,36,90,111),note(true,36,90,112)},true,10.125);
        want(start,0,true,36,36,110);want(start,2,true,41,37,111);want(start,4,true,41,90,112);
        // Two fresh pitches plus a tied common C uniquely form F major
        // even while the old E and G linger. Old note ends cannot undo it.
        m.block({alloff(),note(true,60,0,201),note(true,64,0,202),note(true,67,0,203)},true,11);
        b.block({alloff()},true,11);
        m.block({note(true,65,21,204),note(true,69,21,205),
                 note(false,64,67,202),note(false,67,67,203)},true,11.125);
        start=b.block({note(true,36,20,211),note(false,36,21,211),note(true,36,21,212),
                       note(false,36,68,212),note(true,36,68,213)},true,11.125);
        want(start,0,true,36,20,211);want(start,2,true,41,21,212);want(start,4,true,41,68,213);
        // Releasing one member while other notes still sound updates the
        // chord at the release frame, even without fresh attacks.
        m.block({alloff(),note(true,60),note(true,64),note(true,67)},true,12);
        b.block({alloff(),param(3,1)},true,12);
        m.block({note(false,64,53)},true,12.125);
        start=b.block({note(true,64,52),note(false,64,53),note(true,64,53)},true,12.125);
        want(start,0,true,64,52);want(start,2,true,67,53);
        // Overlapping identical master pitches with distinct note IDs:
        // ending the earlier C must not remove the later C.
        m.block({alloff(),note(true,60,0,301),note(true,64,0,302),note(true,67,0,303)},true,13);
        b.block({alloff(),param(3,0)},true,13);
        auto overlap=m.block({note(true,60,31,304),note(false,60,79,301)},true,13.125);
        assert(overlap.size()==2);want(overlap,0,true,60,31,304);want(overlap,1,false,60,79,301);
        start=b.block({note(true,36,80)},true,13.125);want(start,0,true,36,80);
        // Two chord boundaries inside a single unquantized block.
        m.block({alloff(),note(true,60),note(true,64),note(true,67)},true,14);
        b.block({alloff()},true,14);
        m.block({note(true,65,19),note(true,69,19),note(true,72,19),
                 note(true,67,97),note(true,71,97),note(true,74,97)},true,14.125);
        start=b.block({note(true,36,18),note(false,36,19),note(true,36,19),
                       note(false,36,97),note(true,36,97)},true,14.125);
        want(start,0,true,36,18);want(start,2,true,41,19);want(start,4,true,31,97);
        std::puts("PASS: overlapping offbeat chords, tied common pitch, release-only updates, note IDs and multiple boundaries");
        // Exercise the real master/follower plug-in path with inversion,
        // spread, drop 2 and drop 1+2 voicings of extended chords.
        struct VoicingCase { const char* name; int root; std::vector<int> intervals; };
        const VoicingCase voicings[]={
            {"major",0,{0,4,7}},{"minor",5,{0,3,7}},{"major seventh",2,{0,4,7,11}},
            {"dominant seventh",7,{0,4,7,10}},{"minor ninth",9,{0,2,3,7,10}},
            {"major ninth",0,{0,2,4,7,11}},{"add ninth",5,{0,2,4,7}},
            {"dominant ninth",3,{0,2,4,7,10}},{"dominant thirteenth",10,{0,2,4,7,9,10}},
            {"altered dominant",1,{0,1,4,7,10}}
        };
        unsigned real_cases=0; double beat=20;
        for(const auto& c:voicings) {
            for(unsigned inversion=0;inversion<c.intervals.size();inversion++) {
                std::vector<int> close;
                for(unsigned n=0;n<c.intervals.size();n++) {
                    unsigned j=(n+inversion)%c.intervals.size();
                    close.push_back(60+c.root+c.intervals[j]+(j<inversion?12:0));
                }
                for(int mode=0;mode<5;mode++) {
                    std::vector<int> keys=close;
                    if(mode==1)keys[0]-=12; // open
                    if(mode==2)keys[keys.size()-2]-=12; // drop 2
                    if(mode==3){keys.back()-=12;keys[keys.size()-2]-=12;} // drop 1+2
                    if(mode==4)for(unsigned j=0;j<keys.size();j++)keys[j]+=(j%2?12:-12); // spread
                    std::sort(keys.begin(),keys.end());
                    std::vector<Event> events{alloff()};
                    for(int k:keys)events.push_back(note(true,k,17));
                    m.block(events,true,beat);
                    auto out=b.block({alloff(),param(3,0),param(1,0),note(true,36,17)},true,beat);
                    int shift=c.root>6?c.root-12:c.root;
                    want(out,int(out.size())-1,true,36+shift,17);
                    beat+=.125;
                    ++real_cases;
                }
            }
        }
        std::printf("PASS: %u end-to-end extended chord and voicing cases\n",real_cases);
        // A C6 / Am7 pitch set is inherently ambiguous. The same pitch
        // set must preserve the established name through inversions.
        m.block({alloff(),note(true,60),note(true,64),note(true,67),note(true,69)},true,beat);
        start=b.block({alloff(),param(3,0),note(true,36,10)},true,beat);
        want(start,int(start.size())-1,true,36,10);
        beat+=.125;
        m.block({alloff(),note(true,57),note(true,60),note(true,64),note(true,67)},true,beat);
        start=b.block({alloff(),note(true,36,10)},true,beat);
        want(start,int(start.size())-1,true,36,10);
        std::puts("PASS: ambiguous revoicing retains established root");
        screen=static_cast<const sample_screen_t*>(b.p->get_extension(b.p,SAMPLE_SCREEN_CLAP));
        screen->controls(b.p,ids);assert(ids[0]==0&&ids[1]==3&&ids[2]==2);
        std::array<uint32_t,320*240> pixels{};
        sample_screen_frame_t sf{};sf.pixels=pixels.data();sf.width=320;sf.height=240;sf.stride=320;sf.area=SAMPLE_SCREEN_PAGE;sf.redraw_all=1;sf.colour=0x60cdbb;
        assert(screen->draw(b.p,&sf));
        // The values replace HARM and OCT briefly and then expire. Test
        // the actual rendered button-label pixels, not just parameter state.
        b.block({param(2,0),param(3,0)},true,15);
        std::this_thread::sleep_for(std::chrono::milliseconds(1550));
        sf.height=218;sf.redraw_all=1;
        assert(screen->draw(b.p,&sf));auto idle=pixels;
        b.block({param(3,2),param(2,1)},true,15);
        sf.redraw_all=0;
        assert(screen->draw(b.p,&sf));auto flash=pixels;
        // Actual Melodee page: labels below K2 and K3.
        auto differs=[&](const auto& x,const auto& y,int left,int right) {
            for(int row=186;row<202;row++)for(int col=left;col<right;col++)
                if(x[row*320+col]!=y[row*320+col])return true;
            return false;
        };
        assert(differs(idle,flash,115,205)&&differs(idle,flash,215,307));
        if(auto* ppm=std::fopen("build/follower_flash.ppm","wb")){
            std::fprintf(ppm,"P6\n320 218\n255\n");
            for(unsigned i=0;i<320*218;i++){ auto p=flash[i]; unsigned char rgb[]={static_cast<unsigned char>(p>>16),static_cast<unsigned char>(p>>8),static_cast<unsigned char>(p)};std::fwrite(rgb,1,3,ppm);}
            std::fclose(ppm);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1550));
        assert(screen->draw(b.p,&sf));
        assert(differs(pixels,flash,115,205)&&differs(pixels,flash,215,307));
        assert(!differs(pixels,idle,115,205)&&!differs(pixels,idle,215,307));
        sf.height=144;sf.area=SAMPLE_SCREEN_STRIP;sf.redraw_all=1;
        assert(screen->draw(b.p,&sf));
        std::puts("PASS: temporary Harmony and Octave display, expiration, page and strip rendering");
        sf.height=240;sf.area=SAMPLE_SCREEN_PAGE;sf.redraw_all=1;
        m.block({alloff(),note(true,52),note(true,55),note(true,59),note(true,60),note(true,74)},true,100);
        screen=static_cast<const sample_screen_t*>(m.p->get_extension(m.p,SAMPLE_SCREEN_CLAP));
        assert(screen->draw(m.p,&sf));
        // Export master screen for visual verification.
        if(auto* ppm=std::fopen("build/master.ppm","wb")){
            std::fprintf(ppm,"P6\n320 240\n255\n");
            for(auto p:pixels){unsigned char rgb[]={static_cast<unsigned char>(p>>16),static_cast<unsigned char>(p>>8),static_cast<unsigned char>(p)};std::fwrite(rgb,1,3,ppm);}
            std::fclose(ppm);
        }
        std::puts("PASS: exact frame boundary, major/minor, inversion, smooth voice leading, multi-follower, fallback and dynamic controls");
        std::puts("PASS: descriptor, master passthrough, root changes, latched root, note termination, all notes off, reset, octave, reference and controls");
    }
    entry->deinit();dlclose(lib);return 0;
}
