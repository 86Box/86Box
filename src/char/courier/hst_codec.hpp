/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the 1991 HST model's signal processor and codec.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
#pragma once
// Original DSP0529 and programmable TLC3204x codec. The clock and secondary
// word interpretation follow the 1991 HST codec investigation. No modem
// symbols or training responses are synthesized here.
#include "c25.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <vector>
#include <utility>

namespace courier_hst {
class VariableDsp {
    using Core = courier_board::C25<VariableDsp>;
    static constexpr double pi = 3.14159265358979323846;
    static constexpr double divisor = 2; // the codec runs on the DSP's own clock
    struct Trace {
        std::vector<double> time;
        std::vector<float> sample;
        double at(double t, size_t& hint) const {
            if (time.size()<2 || t<time.front()) return 0;
            if (hint>=time.size() || time[hint]>t) hint=0;
            while (hint+1<time.size() && time[hint+1]<=t) ++hint;
            if (hint+1>=time.size()) return 0;
            const double u=(t-time[hint])/(time[hint+1]-time[hint]);
            double sum=0;
            for (int k=-11;k<=12;++k) {
                const auto j=static_cast<long>(hint)+k;
                if (j<0 || j>=static_cast<long>(time.size())) continue;
                const double d=u-k,w=std::cos(pi*d/25);
                const double sinc=std::fabs(d)<1e-9?1:std::sin(pi*d)/(pi*d);
                sum+=sample[j]*sinc*w*w;
            }
            return sum;
        }
        void add(double t, float s) { time.push_back(t); sample.push_back(s); }
        // Forgets what is long past, where nobody will ask for all of it.
        void trim(size_t& hint) {
            constexpr size_t KEPT=4096;
            if (time.size()<2*KEPT) return;
            const size_t n=time.size()-KEPT;
            time.erase(time.begin(),time.begin()+long(n));
            sample.erase(sample.begin(),sample.begin()+long(n));
            hint=hint>n?hint-n:0;
        }
    } tx, line;
    Core c{*this};
    // The Dual Standard's second C25, which works out V.32's transmit symbols and cancels the
    // echo. Its program and data are one 8K RAM, 6000h of the first one's data. The first holds
    // it with XF to use that RAM, and sees on BIO that it has stopped; it loads its program at
    // the start. That it waits in reset for the first hold is worked out from that program.
    struct Second {
        uint16_t in(unsigned) { return 0xffff; }
        void out(unsigned, uint16_t) {}
        bool bio_low() { return false; }
    } second_board;
    courier_board::C25<Second> echo{second_board};
    std::array<uint16_t,0x2000> shared{};
    bool echo_started=false;
    double echo_now=0;
    // While it only waits for the first one to set a bit it is left behind, until that holds it,
    // as it must to write there, or a sample comes.
    bool echo_waits=false;
    void step_echo(double until) {
        while(echo_now<until) { const auto before=echo.cycles;echo.step();echo_now+=double(echo.cycles-before); }
    }
    void wake_echo(double until) {
        if(!echo_waits)return;
        echo_waits=false;
        if(until<=echo_now)return;
        const auto times=uint64_t((until-echo_now)/Core::WAIT_CYCLES);
        echo.wait(times);echo_now+=double(times*Core::WAIT_CYCLES);
        step_echo(until);
    }
    // The first one has gone from `before` to now.
    void run_echo(double before) {
        if(!c.xf || !echo_started) {
            wake_echo(before);
            if(!echo_started && !c.xf) { echo.reset();echo_started=true; }
            echo_now=std::max(echo_now,now);
            return;
        }
        if(echo_waits)return;
        step_echo(now);
        echo_waits=echo.waits();
    }
    const Trace* far=nullptr;
    size_t line_hint=0;
    size_t hint=0,own_hint=0;
    double returned=0;
    int ta=15,ra=15,tb=28,rb=28,tp=0,rp=0;
    unsigned control=0;
    bool second=false;
    bool legacy_frame_clock=false;
    double deadline=0, max_lag=0;
    // What is said is 4.1 ms old: at() looks at 12 samples to come, and the slowest are 3000 a second.
    double line_period=0,line_at=0,line_said=-0.0041*clock;
    double next_tx=26000,next_rx=26000,delay=0,gain=0,now=0;
    std::deque<unsigned> cmd,rep;
    unsigned in_=0,left=0,out_=0,sent=0;
    bool tone=false, failed=false;
    double hp=0,hp_x=0,hp_y=0,hp_t=0;
    FILE* log=nullptr;
    unsigned plus=0,minus=0,restarts=0;
    uint64_t underruns=0;
    uint16_t last_target=0,last_writer=0,last_301=0,last_301_writer=0;
    double last_write_time=0,last_301_time=0;
    struct Instruction { uint16_t pc,op,dp,tos,ar; int32_t acc; } recent[32]{};
    unsigned recent_n=0;
    // What the log has of the DSP's indirect branches, and of the words that they go by.
    void before_step() {
        if(c.pc==0xf96b && !c.read(uint16_t((c.dp<<7)+14))) {
            auto base=uint16_t(c.dp<<7);
            std::fprintf(log,"%.6f DSP indirect branch F96B DP=%04x target=%04x words:",now/clock,c.dp,c.read(base+14));
            for(unsigned j=0;j<32;++j)std::fprintf(log," %04x",c.read(base+j));
            std::fputc('\n',log);
        }
        if(now>60e6)recent[recent_n++%32]={c.pc,c.fetch(c.pc),c.dp,c.stack[0],c.ar[c.arp],c.acc};
    }
    void after_step(uint16_t ip) {
        const auto v301=c.data[0x301];
        if(v301!=last_301){last_301=v301;last_301_writer=ip;last_301_time=now;}
        const auto target=c.data[0x30e];
        if(target==last_target)return;
        if(!target&&now>60e6&&ip==0xecfc){
            std::fprintf(log,"%.6f word 030e cleared by %04x (was %04x from %04x at %.6f)\n",now/clock,ip,last_target,last_writer,last_write_time/clock);
            std::fprintf(log,"  0301=%04x last changed by %04x at %.6f\n",last_301,last_301_writer,last_301_time/clock);
            for(unsigned n=recent_n>32?recent_n-32:0;n<recent_n;++n){const auto& h=recent[n%32];std::fprintf(log,"  %04x op %04x dp %04x ar %04x acc %08x tos %04x\n",h.pc,h.op,h.dp,h.ar,unsigned(h.acc),h.tos);}
        }
        last_target=target;last_writer=ip;last_write_time=now;
    }
    static int signed6(unsigned v) { v&=63; return v&32?int(v)-64:int(v); }
    bool sync() const { return control&32; }
    double tx_period() const { return divisor*ta*tb; }
    double rx_period() const { return divisor*ra*rb; }
    void secondary(unsigned w) {
        switch(w&3) {
        case 0: ta=w>>9&31; ra=w>>2&31; break;
        case 2: tb=w>>9&63; rb=w>>2&63; break;
        case 1: tp=signed6(w>>9); rp=signed6(w>>2); break;
        case 3: control=w; break;
        }
        if (tx_period()<=0 || rx_period()<=0) failed=true;
        if(log) std::fprintf(log,"%.6f codec %04x tx %.1f rx %.1f\n",now/clock,w,clock/tx_period(),clock/(sync()?tx_period():rx_period()));
    }
    void receive() {
        const double time=now-delay;
        if(far && time>=26000 && (far->time.empty() || time>=far->time.back())) ++underruns;
        double s=far?gain*far->at(time,hint):0;
        if(returned) s+=returned*tx.at(time,own_hint);
        // Telephone transformers/AC coupling remove standing codec DC.
        // Use elapsed receiver time because RX can change sample rate.
        if(hp>0){
            const double dt=hp_t?std::max(0.,now-hp_t)/clock:1./output_rate;
            const double a=std::exp(-2*pi*hp*dt);
            hp_y=a*(hp_y+s-hp_x);hp_x=s;hp_t=now;s=hp_y;
        }
        if(tone) s+=2400*(std::sin(2*pi*350*now/clock)+std::sin(2*pi*440*now/clock));
        c.data[Core::DRR]=uint16_t(int(std::lround(std::clamp(s,-32768.,32767.))))&0xfffc;
        c.request(Core::RINT);
        wake_echo(now);
        echo.data[Core::DRR]=c.data[Core::DRR];
        echo.request(Core::RINT);
    }
    // What the DSP did with its link to the controller, where run_to_exchange() paces it.
    bool paced=false,given=false,sent_word=false;
    bool wants_word() const { return paced && !left && !given && (c.fetch(c.pc)&0xff00)==0x8600; } // IN *,6
public:
    static constexpr double clock=8.064e6;
    static constexpr double output_rate=9600.;
    VariableDsp()=default;
    VariableDsp(const VariableDsp&)=delete;
    VariableDsp& operator=(const VariableDsp&)=delete;
    void init(const std::vector<uint8_t>& image,FILE* output) {
        log=output;
        for(size_t i=0;i<65536;++i) c.program[i]=uint16_t(image[2*i]<<8)|image[2*i+1];
        c.shared_from=0xe000; c.reset();
        c.ram=echo.ram=shared.data();c.ram_mask=echo.ram_mask=0x1fff;
        c.ram_from=0x6000;c.ram_to=0x8000;
        echo.ram_from=0x400;echo.ram_to=0x10000;echo.ram_program=true;
    }
    void join(VariableDsp& peer,double delay_seconds,double attenuation) { far=&peer.tx;delay=delay_seconds*clock;gain=attenuation; }
    // Instead of join(): a line of so many samples a second, each way in its turn. The
    // delay is what the interpolation needs of the samples after.
    void use_line(double rate) { far=&line;line_period=clock/rate;delay=14*line_period;gain=1;hp=100; }
    void hear(int16_t sample) { line.add(line_at,sample);line_at+=line_period;line.trim(hint); }
    double say() {
        const double s=tx.at(line_said,line_hint);
        line_said+=line_period;tx.trim(line_hint);
        return s;
    }
    // How much of what it says the line circuit gives back to it.
    void hybrid_return(double share) { returned=share; }
    // How far the line's own time is from the DSP's: hear() and say() at this pace.
    bool line_due() const { return line_at<=now; }
    // The board's reset line, which stops the DSP and gives the codec its first rates.
    void reset() {
        c.reset();echo_started=echo_waits=false;cmd.clear();rep.clear();in_=left=out_=sent=0;
        ta=ra=15;tb=rb=28;tp=rp=0;control=0;second=false;failed=false;given=sent_word=false;
    }
    void highpass(double hz){hp=hz;}
    void dialtone(bool enable) { tone=enable; }
    uint16_t in(unsigned p) {
        if(p!=6) return p==1?0xffff:0;
        if(!left) {
            unsigned w=0x7f3f;
            if(!cmd.empty()) {w=cmd.front();cmd.pop_front();}
            given=false;
            in_=(w>>8&127)<<6|(w&63);left=13;
        }
        return uint16_t((in_>>--left&1)<<15);
    }
    void out(unsigned p,uint16_t v) {
        if(p!=5)return;
        out_=(out_<<1)|(v>>15);
        if(++sent==13) {rep.push_back((out_>>7&63)<<8|(out_&127));out_=sent=0;sent_word=true;}
    }
    bool bio_low(){return c.xf || echo_now>now;}
    void use_legacy_frame_clock(bool enabled) { legacy_frame_clock=enabled; }
    double max_frame_overrun() const { return max_lag; }
    void run(double cycles) {
        // Carry instruction overshoot into the next host frame. Resetting the
        // deadline to now would slowly outrun the 2400 Hz serial interface.
        deadline+=cycles;
        const double end=legacy_frame_clock ? now+cycles : deadline;
        while(now<end && !failed && !c.faults) {
            const double stop=std::min(end,std::min(next_tx,next_rx));
            while(now<stop && !c.faults) {
                if(wants_word())return;
                const uint64_t before=c.cycles;
                const uint16_t ip=c.pc;
                if(log)before_step();
                const double from=now;
                c.step(); now+=double(c.cycles-before);
                run_echo(from);
                if(log)after_step(ip);
                if(c.pc==0 && now>50e6) {
                    ++restarts;
                    if(log)std::fprintf(log,"%.6f DSP restarted at PC 0000\n",now/clock);
                }
                if(c.cycles==before){failed=true;break;}
                if(paced && sent_word)return;
            }
            if(now>=next_tx) {
                const uint16_t w=c.data[Core::DXR]; c.request(Core::XINT|Core::INT1);
                if(second){second=false;secondary(w);next_tx+=tx_period()/2;}
                else {
                    tx.add(next_tx,(w&3)==3?0.f:float(int16_t(w&0xfffc)));
                    const int k=(w&3)==1?1:(w&3)==2?-1:0;
                    if(k>0)++plus;
                    if(k<0)++minus;
                    if(k && !sync())next_rx+=divisor*k*rp;
                    if(sync())receive();
                    if((w&3)==3){second=true;next_tx+=tx_period()/2;}
                    else {const double interval=tx_period()+divisor*k*tp;if(interval<=0){failed=true;break;}next_tx+=interval;}
                }
            }
            if(now>=next_rx){if(sync())next_rx=now+rx_period();else{receive();next_rx+=rx_period();}}
        }
        max_lag=std::max(max_lag,now-deadline);
    }
    // The DSP starts every exchange with the controller, 2400 a second at rest and 3000 in a
    // call. This runs it until it is about to read a word, which give() has for it, or has sent
    // one, which take() has; or for as many cycles, if it does neither.
    enum class Link { quiet, reads, sent };
    Link run_to_exchange(double cycles) {
        paced=true;sent_word=false;deadline=now;
        run(cycles);
        return sent_word?Link::sent:wants_word()?Link::reads:Link::quiet;
    }
    void give(uint16_t word) { cmd.assign(1,word);given=true; }
    uint16_t take() {
        if(rep.empty())return 0x3f7f;
        const auto r=rep.front();rep.pop_front();return uint16_t(r);
    }
    int exchange(uint16_t word) {
        if(word!=0x7f3f)cmd.push_back(word);
        run(clock/2400);
        if(failed||c.faults) return -2;
        if(rep.empty())return 0x3f7f;
        const auto r=rep.front();rep.pop_front();return r;
    }
    double seconds() const{return now/clock;}
    unsigned resets() const{return restarts;}
    uint64_t gaps() const{return underruns;}
    uint64_t faults() const{return c.faults+echo.faults+unsigned(failed);}
    uint16_t program_counter() const{return c.pc;}
    uint64_t cycles() const{return c.cycles;}
    // None, 0, for a divisor of nothing, which only a damaged ROM sets.
    std::pair<double,double> rates() const {
        const auto rate=[](double period){return period>0?clock/period:0;};
        return {rate(tx_period()),rate(sync()?tx_period():rx_period())};
    }
    std::vector<int16_t> waveform() const {
        size_t p=0; const size_t n=size_t(now/(clock/output_rate));
        std::vector<int16_t> result;result.reserve(n);
        for(size_t i=0;i<n;++i)result.push_back(int16_t(std::clamp(tx.at(i*clock/output_rate,p),-32768.,32767.)));
        return result;
    }
};
}
