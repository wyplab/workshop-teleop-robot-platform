// Read-only historical replay. No transport or hardware driver is linked.
#include "ENET/RobotSim/SimStopResponder.h"
#include "fleet/protocol_trace.hpp"
#include "mediatrace/media_index.hpp"
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#define REQUIRE(test) do { if (!(test)) throw std::runtime_error(#test); } while (0)

static void protocol(int seed) {
    namespace tr = fleet::trace;
    auto trace = tr::load("fleet_scenario_" + std::to_string(seed) + ".ftrace");
    auto replay = tr::replay(trace);
    REQUIRE(trace.streams.size() == 8 && trace.records.size() == 55);
    REQUIRE(replay.passed && replay.outcomes.size() == 55 && replay == tr::replay(trace, 1));
    auto faults = tr::faults(trace, seed);
    REQUIRE(faults.size() == 6 && faults == tr::faults(trace, seed));
    std::set<std::string> names;
    for (auto& f : faults) { REQUIRE(f.passed); names.insert(f.fault); }
    REQUIRE(names.size() == 6);
    auto bytes = tr::encode(trace);
    bytes.back() ^= 1;
    bool rejected = false;
    try { (void)tr::decode(bytes); }
    catch (const std::invalid_argument&) { rejected = true; }
    REQUIRE(rejected);
    std::ofstream file("protocol_" + std::to_string(seed) + ".json");
    file << tr::report(trace, replay, faults, seed, true) << std::endl;
    REQUIRE(file.good());
}

static void timeline() {
    std::ifstream in("timeline.txt");
    std::ofstream out("stops.tsv");
    std::map<std::pair<int,std::string>,SimStopFrame> previous;
    int count = 0, stale = 0, seed;
    std::string robot, task;
    int64_t start, accepted, ackOnly, confirm;
    while (in >> seed >> robot >> task >> start >> accepted >> ackOnly >> confirm) {
        // Each window starts a fresh simulated session. Business timestamps
        // order the checks; a model tick is not a wall-clock latency sample.
        SimHandoff gate;
        TeleopSafety safety;
        SimRobot model;
        SimStopResponder endpoint;
        auto req = gate.begin(ESTOP_OPERATOR, start);
        SimStopFrame ack, probe, sample, scratch;
        auto key = std::make_pair(seed, robot);
        bool retry = previous.count(key);
        if (retry) {
            REQUIRE(!gate.accept(previous.at(key), start));
            ++stale;
        }
        REQUIRE(endpoint.receive(req, safety, model, true, ack));
        REQUIRE(!gate.ready(accepted) && gate.accept(ack, accepted));
        REQUIRE(!gate.consume(ackOnly) && gate.poll(ackOnly, probe));
        REQUIRE(!endpoint.receive(probe, safety, model, true, scratch));
        REQUIRE(!endpoint.afterStep(model, safety, sample));
        auto v = safety.GetOutput();
        model.Step(.02f, v.linear, v.angular, v.pan_rate, v.tilt_rate, v.estop, v.reason);
        REQUIRE(endpoint.afterStep(model, safety, sample));
        REQUIRE(gate.accept(sample, confirm) && gate.consume(confirm) && !gate.consume(confirm));
        previous[key] = ack;
        out << seed << '\t' << robot << '\t' << task << '\t' << start << '\t' << accepted
            << '\t' << ackOnly << '\t' << confirm << '\t' << retry << '\n';
        ++count;
    }
    out.flush();
    REQUIRE(in.eof() && out.good() && count == 110 && stale == 44);
    std::cout << "SIM PASS windows=" << count << " stale_ack_rejected=" << stale << '\n';
}

static void mediaCheck() {
    std::ifstream manifest("manifest.tsv");
    std::ofstream missing("missing.tsv");
    std::string line;
    while (std::getline(manifest, line))
        if (line.find("sync_business_ms") != 0) missing << line << '\n';
    missing.close();
    REQUIRE(manifest.eof() && missing.good());
    bool rejected = false;
    try { (void)media::loadMediaIndex("source.avi", "missing.tsv"); }
    catch (const std::runtime_error&) { rejected = true; }
    REQUIRE(rejected);
    auto index = media::loadMediaIndex("source.avi","manifest.tsv");
    REQUIRE(index.sync_business_ms == 900000);
    auto hits = media::associate(index, std::string("events.tsv"), 500, 500);
    REQUIRE(hits.size() == 3);
    std::ofstream out("media.tsv");
    for (const auto& h : hits) {
        REQUIRE(!h.empty && h.first_ordinal <= h.last_ordinal && h.last_ordinal < index.frames.size());
        out << h.task << '\t' << h.name << '\t' << h.business_ms << '\t'
            << h.predicted_capture_ms << '\t' << h.residual_ms << '\t'
            << h.first_ordinal << '\t' << h.last_ordinal << '\n';
    }
    auto pre = media::associate(index, std::vector<media::BusinessEvent>{{"t","pre",105}},500,500);
    REQUIRE(pre.size() == 1 && pre.front().empty);
    std::cout << "MEDIA PASS windows=3 before_sync=empty missing_sync=rejected\n";
}

int main() try {
    for (int seed : {42,43}) protocol(seed);
    std::cout << "PROTOCOL PASS records=110 faults=12 corrupted_rejected=2\n";
    timeline();
    mediaCheck();
} catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << '\n';
    return 1;
}
