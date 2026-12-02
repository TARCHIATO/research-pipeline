# Deterministic complete-packet simulation example.
# A packet may be followed by a deliberate post-encode fault, for example:
# fault layer=mold truncate=1
session TESTSESS01

packet sequence=1
S locate=0 tracking=1 timestamp=100 event=O
R locate=7 tracking=2 timestamp=200 stock=TEST market=Q financial=N round_lot=100 round_only=N issue_class=C issue_subtype="  " authenticity=P threshold=N ipo=N tier=1 etp=N leverage=1 inverse=N

packet sequence=3
A locate=7 tracking=3 timestamp=300 order=1001 side=B shares=100 stock=TEST price=123450
D locate=7 tracking=4 timestamp=400 order=1001

heartbeat sequence=5
end_session sequence=5

end
