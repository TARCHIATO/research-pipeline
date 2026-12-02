#include <cassert>
#include <iostream>

#include "sim/ScenarioDsl.h"

int main() {
    const auto valid = lob::sim::parse_scenario(R"(
# deterministic representative lifecycle
session TESTSESS01
packet sequence=100
S locate=0 tracking=1 timestamp=1000 event=O
R locate=7 tracking=2 timestamp=2000 stock=TEST market=Q financial=N round_lot=100 round_only=N issue_class=C issue_subtype="  " authenticity=P threshold=N ipo=N tier=1 etp=Y leverage=3 inverse=N
packet sequence=102
A locate=7 tracking=3 timestamp=3000 order=9000000000 side=B shares=100 stock=TEST price=123450
D locate=7 tracking=4 timestamp=4000 order=9000000000
end
)");
    assert(valid);
    assert(valid.scenario.session == "TESTSESS01");
    assert(valid.scenario.packets.size() == 2);
    assert(valid.scenario.packets[0].messages.size() == 2);
    assert(valid.scenario.packets[0].messages[1][33] == 'Y');
    assert(valid.scenario.packets[1].first_sequence == 102);
    assert(valid.scenario.packets[1].messages[0][0] == 'A');

    const auto controls = lob::sim::parse_scenario(
        "session TESTSESS01\nheartbeat sequence=7\n"
        "end_session sequence=7\nend\n");
    assert(controls && controls.scenario.packets.size() == 2);
    assert(controls.scenario.packets[0].kind ==
           lob::sim::ScenarioPacketKind::Heartbeat);
    assert(controls.scenario.packets[1].kind ==
           lob::sim::ScenarioPacketKind::EndOfSession);
    assert(controls.scenario.packets[0].messages.empty());

    const auto multi_session = lob::sim::parse_scenario(
        "session TESTSESS01\nheartbeat sequence=1\n"
        "session TESTSESS02\nheartbeat sequence=100\n"
        "session TESTSESS01\nheartbeat sequence=2\nend\n");
    assert(multi_session && multi_session.scenario.packets.size() == 3);
    assert(multi_session.scenario.packets[0].session == "TESTSESS01");
    assert(multi_session.scenario.packets[1].session == "TESTSESS02");
    assert(multi_session.scenario.packets[2].session == "TESTSESS01");

    const auto load = lob::sim::parse_scenario(
        "session TESTSESS01\npacket sequence=100\n"
        "S locate=0 tracking=1 timestamp=1 event=O\n"
        "S locate=0 tracking=2 timestamp=2 event=Q\n"
        "repeat count=2 interval_ns=0\nend\n");
    assert(load && load.scenario.packets.size() == 3);
    assert(load.scenario.packets[0].first_sequence == 100);
    assert(load.scenario.packets[1].first_sequence == 102);
    assert(load.scenario.packets[2].first_sequence == 104);
    assert(!load.scenario.packets[0].delay_before_ns);
    assert(load.scenario.packets[1].delay_before_ns == 0);
    assert(load.scenario.packets[2].delay_before_ns == 0);

    const auto administration = lob::sim::parse_scenario(R"(
session TESTSESS01
packet sequence=1
H locate=7 tracking=1 timestamp=1 stock=TEST state=P reason=LUDP
Y locate=7 tracking=2 timestamp=2 stock=TEST action=2
L locate=7 tracking=3 timestamp=3 participant=ABCD stock=TEST primary=Y mode=P state=A
V locate=0 tracking=4 timestamp=4 level1=390000 level2=360000 level3=330000
W locate=0 tracking=5 timestamp=5 level=2
K locate=0 tracking=6 timestamp=6 stock=TEST release=34200 qualifier=A price=250000
J locate=7 tracking=7 timestamp=7 stock=TEST reference=250000 upper=275000 lower=225000 extension=2
h locate=7 tracking=8 timestamp=8 stock=TEST market=Q action=H
O locate=7 tracking=9 timestamp=9 stock=TEST eligible=Y minimum=160000 maximum=240000 near_price=200000 near_time=50000000000 lower=180000 upper=220000
end
)");
    assert(administration);
    assert(administration.scenario.packets[0].messages.size() == 9);
    assert(administration.scenario.packets[0].messages.front()[0] == 'H');
    assert(administration.scenario.packets[0].messages.back()[0] == 'O');

    const auto orders_and_trades = lob::sim::parse_scenario(R"(
session TESTSESS01
packet sequence=1
F locate=7 tracking=1 timestamp=1 order=9000000001 side=S shares=100 stock=TEST price=123400 attribution=ABCD
E locate=7 tracking=2 timestamp=2 order=9000000001 shares=10 match=8000000001
C locate=7 tracking=3 timestamp=3 order=9000000001 shares=5 match=8000000002 printable=N price=123300
X locate=7 tracking=4 timestamp=4 order=9000000001 shares=5
U locate=7 tracking=5 timestamp=5 original=9000000001 replacement=9000000002 shares=80 price=123500
P locate=7 tracking=6 timestamp=6 side=B shares=50 stock=TEST price=123600 match=8000000003
Q locate=7 tracking=7 timestamp=7 shares=5000000000 stock=TEST price=123700 match=8000000004 cross=C
B locate=7 tracking=8 timestamp=8 match=8000000004
I locate=7 tracking=9 timestamp=9 paired=1000 imbalance=200 direction=B stock=TEST far=123000 near=123100 current=123200 cross=A variation=3
N locate=7 tracking=10 timestamp=10 stock=TEST interest=A
end
)");
    assert(orders_and_trades);
    assert(orders_and_trades.scenario.packets[0].messages.size() == 10);
    constexpr char types[] = "FECXUPQBIN";
    for (std::size_t index = 0; index < 10; ++index) {
        assert(orders_and_trades.scenario.packets[0].messages[index][0] ==
               static_cast<std::uint8_t>(types[index]));
    }

    auto invalid = lob::sim::parse_scenario(
        "session TESTSESS01\npacket sequence=1\nS locate=0 tracking=1 "
        "timestamp=1 event=O event=C\nend\n");
    assert(!invalid && invalid.error == lob::sim::DslError::DuplicateField);
    assert(invalid.line == 3);
    invalid = lob::sim::parse_scenario(
        "session TESTSESS01\npacket sequence=1\nZ locate=0 tracking=1 "
        "timestamp=1\nend\n");
    assert(!invalid && invalid.error == lob::sim::DslError::UnsupportedMessage);
    invalid = lob::sim::parse_scenario(
        "session TESTSESS01\npacket sequence=1\nR locate=7 tracking=1 "
        "timestamp=1 stock=\"BROKEN\nend\n");
    assert(!invalid && invalid.error == lob::sim::DslError::UnterminatedQuote);
    invalid = lob::sim::parse_scenario(
        "session TESTSESS01\npacket sequence=nope\nend\n");
    assert(!invalid && invalid.error == lob::sim::DslError::InvalidValue);
    invalid = lob::sim::parse_scenario(
        "session TESTSESS01\npacket sequence=1\nU locate=7 tracking=1 "
        "timestamp=1 original=1 replacement=1 shares=1 price=1\nend\n");
    assert(!invalid && invalid.error == lob::sim::DslError::InvalidValue);
    invalid = lob::sim::parse_scenario(
        "session TESTSESS01\npacket sequence=1\nW locate=0 tracking=1 "
        "timestamp=1 level=4\nend\n");
    assert(!invalid && invalid.error == lob::sim::DslError::InvalidValue);
    invalid = lob::sim::parse_scenario(
        "session TESTSESS01\npacket sequence=1\n"
        "heartbeat sequence=1\nend\n");
    assert(!invalid && invalid.error == lob::sim::DslError::InvalidOrder);
    invalid = lob::sim::parse_scenario(
        "session TESTSESS01\nheartbeat sequence=1\n"
        "S locate=0 tracking=1 timestamp=1 event=O\nend\n");
    assert(!invalid && invalid.error == lob::sim::DslError::InvalidOrder);
    invalid = lob::sim::parse_scenario(
        "session TESTSESS01\nheartbeat sequence=1\n"
        "repeat count=0 interval_ns=1\nend\n");
    assert(!invalid && invalid.error == lob::sim::DslError::InvalidValue);
    invalid = lob::sim::parse_scenario(
        "session TESTSESS01\npacket sequence=18446744073709551615\n"
        "S locate=0 tracking=1 timestamp=1 event=O\n"
        "repeat count=1 interval_ns=0\nend\n");
    assert(!invalid && invalid.error == lob::sim::DslError::InvalidValue);
    invalid = lob::sim::parse_scenario(
        "session TESTSESS01\nheartbeat sequence=1\n"
        "repeat count=1000000 interval_ns=0\nend\n");
    assert(!invalid && invalid.error == lob::sim::DslError::InvalidValue);
    std::cout << "Strict scenario DSL foundation tests passed\n";
}
