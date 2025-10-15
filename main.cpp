// Wireless Network Simulator (C++17)
// ------------------------------------------------------------
// Models UDP-like vs TCP-like (stop-and-wait ARQ) over a lossy
// wireless channel with delay, jitter, and bandwidth constraints.
// No external dependencies beyond the C++17 standard library.
//
// Build:  g++ -std=gnu++17 -O2 -Wall -Wextra -o sim main.cpp
// Run:    ./sim --mode tcp   (or --mode udp)
// Example with custom params:
//         ./sim --mode tcp --packets 200 --loss 0.1 --delay 30 \
//               --jitter 10 --bw 5 --timeout 120 --size 1000
// ------------------------------------------------------------

#include <bits/stdc++.h>
using namespace std;

// ------------------------- Utilities -------------------------
struct CmdArgs {
    string mode = "tcp";           // "tcp" or "udp"
    int packets = 100;             // number of data packets to send
    int payload_bytes = 800;       // size of each data packet (not counting headers)
    double loss_prob = 0.05;       // channel packet loss probability
    double base_delay_ms = 20.0;   // one-way base propagation delay (ms)
    double jitter_ms = 5.0;        // additional random delay in [0, jitter] (ms)
    double bandwidth_mbps = 10.0;  // link bandwidth (Mb/s)
    double timeout_ms = 200.0;     // TCP retransmission timeout (ms)
    unsigned rng_seed = 42;        // RNG seed for reproducibility
    bool verbose = false;          // log per-packet events
};

CmdArgs parse_args(int argc, char** argv){
    CmdArgs a;
    for(int i=1;i<argc;i++){
        string k = argv[i];
        auto need = [&](int i){ if(i+1>=argc) { cerr<<"Missing value for "<<k<<"\n"; exit(1);} };
        if(k=="--mode")            { need(i); a.mode = argv[++i]; }
        else if(k=="--packets")    { need(i); a.packets = stoi(argv[++i]); }
        else if(k=="--size")       { need(i); a.payload_bytes = stoi(argv[++i]); }
        else if(k=="--loss")       { need(i); a.loss_prob = stod(argv[++i]); }
        else if(k=="--delay")      { need(i); a.base_delay_ms = stod(argv[++i]); }
        else if(k=="--jitter")     { need(i); a.jitter_ms = stod(argv[++i]); }
        else if(k=="--bw")         { need(i); a.bandwidth_mbps = stod(argv[++i]); }
        else if(k=="--timeout")    { need(i); a.timeout_ms = stod(argv[++i]); }
        else if(k=="--seed")       { need(i); a.rng_seed = (unsigned)stoul(argv[++i]); }
        else if(k=="--verbose")    { a.verbose = true; }
        else { cerr<<"Unknown arg: "<<k<<"\n"; exit(1);}    }
    if(a.mode!="tcp" && a.mode!="udp") { cerr<<"--mode must be tcp or udp\n"; exit(1);}    
    return a;
}

// ------------------------- Event Loop ------------------------
struct Event {
    double t_ms;                           // simulation time in milliseconds
    uint64_t id;                           // tie-breaker id to keep strict ordering
    function<void()> action;               // callback to run at time t
    bool operator<(Event const& other)const{
        if (t_ms != other.t_ms) return t_ms > other.t_ms; // min-heap via priority_queue
        return id > other.id;
    }
};

struct Scheduler {
    priority_queue<Event> pq;
    double now_ms = 0.0;
    uint64_t next_id = 0;
    void schedule(double t_ms, function<void()> f){
        pq.push(Event{t_ms, next_id++, std::move(f)});
    }
    void run(){
        while(!pq.empty()){
            auto e = pq.top(); pq.pop();
            now_ms = e.t_ms;
            e.action();
        }
    }
};

// --------------------------- Packets -------------------------
struct Packet {
    uint64_t seq = 0;        // sequence id
    bool is_ack = false;     // data or ack
    int size_bytes = 0;      // payload+header size for serialization delay
    double tx_time_ms = 0;   // when put on the wire (sender perspective)
};

// --------------------------- Channel -------------------------
struct Channel {
    Scheduler& sched;
    std::mt19937 rng;
    std::uniform_real_distribution<> uni{0.0,1.0};

    double loss_prob;        // drop probability per packet
    double base_delay_ms;    // base one-way delay
    double jitter_ms;        // max extra delay
    double bandwidth_mbps;   // Mb/s

    // simple serialization model: maintain next-available time for TX direction
    double next_free_tx_ms = 0.0;
    double next_free_rx_ms = 0.0; // opposite direction (ACKs)

    function<void(const Packet&)> deliver_to_b; // user equipment -> base station direction consumer
    function<void(const Packet&)> deliver_to_a; // base station -> user equipment direction consumer

    Channel(Scheduler& s, unsigned seed, double loss, double delay, double jit, double bw)
        : sched(s), rng(seed), loss_prob(loss), base_delay_ms(delay), jitter_ms(jit), bandwidth_mbps(bw) {}

    double serialization_ms(int bytes) const {
        // time (ms) = (bytes * 8 bits) / (bw Mb/s * 1e6) * 1e3
        double ms = (double)bytes * 8.0 / (bandwidth_mbps * 1e6) * 1e3;
        return ms;
    }

    double random_jitter(){ return (jitter_ms<=0)?0.0: std::uniform_real_distribution<>(0.0, jitter_ms)(rng); }

    bool drop(){ return uni(rng) < loss_prob; }

    // A -> B direction
    void send_a_to_b(const Packet& p){
        if(drop()) return; // lost on A->B
        double ser = serialization_ms(p.size_bytes);
        double start = max(sched.now_ms, next_free_tx_ms);
        double arrive = start + ser + base_delay_ms + random_jitter();
        next_free_tx_ms = start + ser; // link becomes free after serialization
        sched.schedule(arrive, [this,p]{ if(deliver_to_b) deliver_to_b(p); });
    }

    // B -> A direction (ACKs)
    void send_b_to_a(const Packet& p){
        if(drop()) return; // lost on B->A
        double ser = serialization_ms(p.size_bytes);
        double start = max(sched.now_ms, next_free_rx_ms);
        double arrive = start + ser + base_delay_ms + random_jitter();
        next_free_rx_ms = start + ser;
        sched.schedule(arrive, [this,p]{ if(deliver_to_a) deliver_to_a(p); });
    }
};

// ------------------------- Metrics ---------------------------
struct Metrics {
    int data_sent = 0;            // packets
    int data_delivered = 0;       // packets
    int acks_sent = 0;            // count
    int acks_delivered = 0;       // count
    int data_lost = 0;            // inferred as sent - delivered (approx)
    double first_send_ms = NAN;
    double last_deliver_ms = 0.0;
    double sum_latency_ms = 0.0;
    double max_latency_ms = 0.0;

    void on_send(double t){ if(std::isnan(first_send_ms)) first_send_ms = t; }
    void on_deliver(double sent_t, double now){
        double rtt = now - sent_t;
        sum_latency_ms += rtt;
        max_latency_ms = max(max_latency_ms, rtt);
        last_deliver_ms = max(last_deliver_ms, now);
    }

    void print_summary(const CmdArgs& a, const string& label) const {
        double sim_time_s = max(1e-9, last_deliver_ms - (std::isnan(first_send_ms)?0:first_send_ms)) / 1000.0;
        double avg_latency = (data_delivered>0)? (sum_latency_ms / data_delivered) : 0.0;
        double loss_rate = (data_sent>0)? (1.0 - (double)data_delivered / data_sent) : 0.0;
        double total_bytes = (double)data_delivered * a.payload_bytes;
        double throughput_mbps = (sim_time_s>0)? (total_bytes * 8.0 / 1e6) / sim_time_s : 0.0;

        cout << "===== "<<label<<" Summary =====\n";
        cout << "Mode: "<<a.mode<<"\n";
        cout << "Packets sent: "<<data_sent<<", delivered: "<<data_delivered
             <<", acks delivered: "<<acks_delivered<<"\n";
        cout << fixed << setprecision(3);
        cout << "Avg latency (ms): "<<avg_latency<<"\n";
        cout << "Max latency (ms): "<<max_latency_ms<<"\n";
        cout << "Loss rate: "<<loss_rate*100.0<<"%\n";
        cout << "Throughput: "<<throughput_mbps<<" Mb/s\n";
        cout << "Total sim time: "<<sim_time_s<<" s\n";
    }
};

// --------------------------- UDP -----------------------------
struct UdpFlow {
    Scheduler& sched; Channel& ch; CmdArgs a; Metrics m;
    UdpFlow(Scheduler& s, Channel& c, CmdArgs args): sched(s), ch(c), a(std::move(args)) {}

    void start(){
        ch.deliver_to_b = [&](const Packet& p){ on_data_at_receiver(p); };
        // No ACK path used
        double t = sched.now_ms;
        for(int i=0;i<a.packets;i++){
            Packet p; p.seq=i; p.is_ack=false; p.size_bytes=a.payload_bytes; p.tx_time_ms = 0;
            sched.schedule(t, [this,p]{ send_data(p); });
            // pace sends by serialization time to avoid infinite queueing
            t += ch.serialization_ms(a.payload_bytes);
        }
    }

    void send_data(Packet p){
        p.tx_time_ms = sched.now_ms;
        m.on_send(p.tx_time_ms);
        m.data_sent++;
        if(a.verbose) cerr << "UDP SEND seq="<<p.seq<<" at="<<p.tx_time_ms<<"ms\n";
        ch.send_a_to_b(p);
    }

    void on_data_at_receiver(const Packet& p){
        m.data_delivered++;
        m.on_deliver(p.tx_time_ms, sched.now_ms);
        if(a.verbose) cerr << "UDP RECV seq="<<p.seq<<" at="<<sched.now_ms<<"ms\n";
    }
};

// --------------------------- TCP (Stop-and-Wait) -------------
struct TcpFlow {
    Scheduler& sched; Channel& ch; CmdArgs a; Metrics m;
    int next_seq = 0;
    bool awaiting_ack = false;
    Packet in_flight{}; // last sent data packet

    TcpFlow(Scheduler& s, Channel& c, CmdArgs args): sched(s), ch(c), a(std::move(args)) {}

    void start(){
        ch.deliver_to_b = [&](const Packet& p){ on_data_at_receiver(p); };
        ch.deliver_to_a = [&](const Packet& p){ on_ack_at_sender(p); };
        // kick off first send
        try_send();
    }

    void try_send(){
        if(awaiting_ack) return;
        if(next_seq >= a.packets) return; // done
        in_flight = Packet{ (uint64_t)next_seq, false, a.payload_bytes, sched.now_ms };
        m.on_send(in_flight.tx_time_ms);
        m.data_sent++;
        awaiting_ack = true;
        if(a.verbose) cerr << "TCP SEND seq="<<in_flight.seq<<" at="<<in_flight.tx_time_ms<<"ms\n";
        ch.send_a_to_b(in_flight);
        // schedule timeout
        double due = sched.now_ms + a.timeout_ms;
        sched.schedule(due, [this, expected_seq=in_flight.seq]{ on_timeout(expected_seq); });
    }

    void on_timeout(uint64_t expected_seq){
        if(!awaiting_ack) return; // already acked
        if(in_flight.seq != expected_seq) return; // new packet in flight
        if(a.verbose) cerr << "TCP TIMEOUT seq="<<expected_seq<<" at="<<sched.now_ms<<"ms -> RETRANSMIT\n";
        // retransmit
        in_flight.tx_time_ms = sched.now_ms;
        m.on_send(in_flight.tx_time_ms);
        m.data_sent++;
        ch.send_a_to_b(in_flight);
        double due = sched.now_ms + a.timeout_ms;
        sched.schedule(due, [this, expected_seq=in_flight.seq]{ on_timeout(expected_seq); });
    }

    void on_data_at_receiver(const Packet& p){
        // deliver to app and send ACK back
        m.data_delivered++;
        m.on_deliver(p.tx_time_ms, sched.now_ms);
        if(a.verbose) cerr << "TCP RECV seq="<<p.seq<<" at="<<sched.now_ms<<"ms -> ACK\n";
        Packet ack; ack.seq = p.seq; ack.is_ack = true; ack.size_bytes = 40; // tiny ack
        ch.send_b_to_a(ack);
        m.acks_sent++;
    }

    void on_ack_at_sender(const Packet& ack){
        if(!awaiting_ack) return;
        if(ack.seq != in_flight.seq) return; // ignore out-of-date
        awaiting_ack = false;
        m.acks_delivered++;
        if(a.verbose) cerr << "TCP ACK seq="<<ack.seq<<" at="<<sched.now_ms<<"ms\n";
        next_seq++;
        try_send();
    }
};

// ------------------------------ main -------------------------
int main(int argc, char** argv){
    ios::sync_with_stdio(false);
    cin.tie(nullptr);

    CmdArgs a = parse_args(argc, argv);

    Scheduler sched;
    Channel ch(sched, a.rng_seed, a.loss_prob, a.base_delay_ms, a.jitter_ms, a.bandwidth_mbps);

    if(a.mode == "udp"){
        UdpFlow udp(sched, ch, a);
        udp.start();
        sched.run();
        udp.m.print_summary(a, "UDP Flow");
    } else {
        TcpFlow tcp(sched, ch, a);
        tcp.start();
        sched.run();
        tcp.m.print_summary(a, "TCP (Stop-and-Wait)");
    }
    return 0;
}

