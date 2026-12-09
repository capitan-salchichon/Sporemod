// mock_main.cpp -- Linux simulation harness for ChiefObserver.cpp (see run_mock_tests.sh).
// Each scenario runs in its own process (the observer keeps global state).
#include "mock_stdafx.h"
#include "ChiefObserver.transformed.cpp"   // the real ChiefObserver.cpp with only include/DETOUR lines adapted

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <tuple>

uintptr_t baseAddress = 0;

static int g_fail = 0, g_total = 0;
#define EXPECT(cond, msg) do { ++g_total; if (!(cond)) { ++g_fail; std::printf("  FAIL: %s  [%s]\n", msg, #cond); } else { std::printf("  ok:   %s\n", msg); } } while (0)

static std::string ReadFile(const std::string& path)
{
	std::ifstream in(path);
	std::stringstream ss; ss << in.rdbuf();
	return ss.str();
}
static int Count(const std::string& hay, const std::string& needle)
{
	int n = 0; size_t pos = 0;
	while ((pos = hay.find(needle, pos)) != std::string::npos) { ++n; pos += needle.size(); }
	return n;
}

// What the "original ForwardWalkTree" received.
typedef std::tuple<float, double, void*, void*, void*, void*, void*, void*> CallArgs;
static std::vector<CallArgs> g_originalCalls;
static int MockOriginal(float f, double d, void* a, void* b, void* c, void* e, void* g, void* h)
{
	g_originalCalls.push_back(CallArgs(f, d, a, b, c, e, g, h));
	return 0x1000 + (int)g_originalCalls.size();   // distinct value per call: the detour must hand it back unchanged
}

static const std::string kDir = "/tmp/mock_mod/";
static const std::string kIni = kDir + "TribalChiefObserver.ini";
static const std::string kLog = kDir + "TribalChiefObserver.log";
static const uint32_t kThunkVA = 0x401000;              // image base 0x400000 + 0x1000 => offset 0x1000 inside the fake image

static void WriteIni(const std::string& body) { std::ofstream o(kIni); o << "[Observer]\n" << body; }

static void FillFakeThunk()
{
	MockInitImage();
	for (int i = 0; i < 32; ++i) Win().image[0x1000 + i] = (uint8_t)(0x30 + i * 5);   // 32 distinct bytes
	baseAddress = (uintptr_t)Win().image;
}
static std::string FakeThunkHex(int n) { return tco::BytesToHex(Win().image + 0x1000, (size_t)n); }

typedef ForwardWalkTree_detour Det;
static int g_returnMismatches = 0;
static void CallHook(void* creature, float f = 1.5f, double t = 2.5)
{
	const int expected = 0x1000 + (int)g_originalCalls.size() + 1;
	const int got = Det::detoured_function(f, t, (void*)0x11, creature, (void*)0x33, (void*)0x44, (void*)0x55, (void*)0x66);
	if (got != expected) ++g_returnMismatches;
}

int main(int argc, char** argv)
{
	const std::string scenario = argc > 1 ? argv[1] : "";
	std::system(("rm -rf " + kDir + " && mkdir -p " + kDir).c_str());
	FillFakeThunk();
	Det::test_original = MockOriginal;

	if (scenario == "probe") {
		std::printf("scenario probe (hook_target=none)\n");
		WriteIni("hook_target=none\n");
		ChiefObserver::Attach(nullptr);
		std::string log = ReadFile(kLog);
		EXPECT(Count(log, "PROBE MODE") == 1, "probe mode announced");
		EXPECT(Det::attached_address == 0 && CitizenUpdate_detour::attached_address == 0, "no detour attached in probe mode");
	}
	else if (scenario == "nobytes") {
		std::printf("scenario nobytes\n");
		WriteIni("hook_target=thunk\nthunk_address=0x401000\n");
		ChiefObserver::Attach(nullptr);
		std::string log = ReadFile(kLog);
		EXPECT(Count(log, "NO_EXPECTED_BYTES") == 1, "missing expected_bytes reported");
		EXPECT(Count(log, "bytes at the candidate address") == 1, "probe dump written for manual verification");
		EXPECT(Det::attached_address == 0, "no detour attached");
	}
	else if (scenario == "badbytes") {
		std::printf("scenario badbytes\n");
		std::string good = FakeThunkHex(16);
		std::string bad = good; bad[0] = (bad[0] == 'A') ? 'B' : 'A';
		WriteIni("hook_target=thunk\nthunk_address=0x401000\nexpected_bytes=" + bad + "\n");
		ChiefObserver::Attach(nullptr);
		std::string log = ReadFile(kLog);
		EXPECT(Count(log, "MISMATCH") >= 1, "wrong bytes detected");
		EXPECT(Det::attached_address == 0, "no detour attached on mismatch");
	}
	else if (scenario == "short") {
		std::printf("scenario short expected_bytes\n");
		WriteIni("hook_target=thunk\nthunk_address=0x401000\nexpected_bytes=" + FakeThunkHex(8) + "\n");
		ChiefObserver::Attach(nullptr);
		EXPECT(Count(ReadFile(kLog), "EXPECTED_TOO_SHORT") == 1, "8 bytes are not enough");
		EXPECT(Det::attached_address == 0, "no detour attached");
	}
	else if (scenario == "outside") {
		std::printf("scenario outside\n");
		WriteIni("hook_target=thunk\nthunk_address=0x410000\nexpected_bytes=" + FakeThunkHex(16) + "\n");
		ChiefObserver::Attach(nullptr);
		EXPECT(Count(ReadFile(kLog), "outside the main module") == 1, "address outside the image rejected");
		EXPECT(Det::attached_address == 0, "no detour attached");
	}
	else if (scenario == "nonexec") {
		std::printf("scenario non-executable memory\n");
		Win().executable = false;
		WriteIni("hook_target=thunk\nthunk_address=0x401000\nexpected_bytes=" + FakeThunkHex(16) + "\n");
		ChiefObserver::Attach(nullptr);
		EXPECT(Count(ReadFile(kLog), "not readable executable memory") == 1, "non-executable memory rejected");
		EXPECT(Det::attached_address == 0, "no detour attached");
	}
	else if (scenario == "basemismatch") {
		std::printf("scenario ModAPI base mismatch\n");
		WriteIni("hook_target=thunk\nthunk_address=0x401000\nexpected_bytes=" + FakeThunkHex(16) + "\n");
		baseAddress += 0x1000;
		ChiefObserver::Attach(nullptr);
		EXPECT(Count(ReadFile(kLog), "differs from the main module base") == 1, "inconsistent base rejected");
		EXPECT(Det::attached_address == 0, "no detour attached");
	}
	else if (scenario == "thunkauto" || scenario == "thunkauto_nomatch") {
		const bool nomatch = scenario == "thunkauto_nomatch";
		std::printf("scenario %s\n", scenario.c_str());
		// Real captured bytes of cCreatureCitizen::Update placed at offset 0x1000 of the fake image.
		std::vector<uint8_t> real;
		{
			const char* fx = std::getenv("TCO_FIXTURE");
			std::ifstream in(fx ? fx : "fixtures/update_steam2017.hex");
			std::string line, text;
			while (std::getline(in, line)) if (!line.empty() && line[0] != '#') text += line + "\n";
			tco::ParseHexBytes(text, real);
		}
		EXPECT(real.size() == 1024, "fixture with the real Update bytes loaded");
		if (!nomatch) {
			std::memcpy(Win().image + 0x1000, real.data(), real.size());
			int32_t rel = (int32_t)(0x1500 - (0x1000 + 0x1BB + 5));        // make the call land inside the fake image
			std::memcpy(Win().image + 0x1000 + 0x1BB + 1, &rel, 4);
		}
		if (!nomatch) { Win().image[0x1500] = 0xE9; int32_t rel = 0x2000; std::memcpy(Win().image + 0x1501, &rel, 4); }   // someone already patched the callee
		WriteIni("hook_target=thunk_auto\n");
		ChiefObserver::Attach(nullptr);
		std::string log = ReadFile(kLog);
		EXPECT(Count(log, "hook_target: thunk_auto") == 1, "thunk_auto selected");
		if (!nomatch) {
			EXPECT(Count(log, "WALKTREE_CALLSITE: call at Update+0x1BB") == 1, "call site found at Update+0x1BB");
			EXPECT(Det::attached_address == baseAddress + 0x1500, "ForwardWalkTree detour attached at the address decoded from the call");
			EXPECT(CitizenUpdate_detour::attached_address == 0, "the Update detour is NOT attached in this mode");
			EXPECT(Count(log, "bytes at the call target (64):") == 1, "callee bytes recorded in the log");
			EXPECT(Count(log, "DetourAttach OK on ForwardWalkTree (located from the call site") == 1, "attach logged");
			EXPECT(Count(log, "TARGET_ALREADY_PATCHED (ForwardWalkTree): the function starts with jmp rel32 (E9)") == 1, "an existing jump at the target is reported");
			EXPECT(Count(log, "TARGET_ALREADY_PATCHED (cCreatureCitizen::Update)") == 0, "no false report for an unpatched function");
		} else {
			EXPECT(Count(log, "found 0 time(s)") == 1, "no match reported");
			EXPECT(Det::attached_address == 0 && CitizenUpdate_detour::attached_address == 0, "nothing attached when the pattern does not match");
		}
	}
	else if (scenario == "update") {
		std::printf("scenario update (default hook target, no .ini at all)\n");
		typedef CitizenUpdate_detour UDet;
		struct Rec { Simulator::cCreatureCitizen* self; int dt; };
		static std::vector<Rec> origCalls;
		struct Orig { static void Fn(Simulator::cCreatureCitizen* self, int dt) { origCalls.push_back({ self, dt }); } };
		UDet::test_original = Orig::Fn;
		// Fake machine code for cCreatureCitizen::Update (offset 0x1000): a call to a real-looking forwarder (0x1200),
		// a call to something that is NOT a forwarder (0x1300) and a call that leaves the image.
		{
			uint8_t* im = Win().image;
			auto PutCall = [&](uint32_t at, uint32_t target) { im[at] = 0xE8; int32_t rel = (int32_t)(target - (at + 5)); std::memcpy(im + at + 1, &rel, 4); };
			PutCall(0x1040, 0x1200);
			PutCall(0x1080, 0x1300);
			PutCall(0x10C0, 0x7FFF00);                          // outside the 0x4000-byte fake image
			for (int i = 0; i < 9; ++i) { im[0x1200 + i * 4] = 0xFF; im[0x1201 + i * 4] = 0x74; im[0x1202 + i * 4] = 0x24; im[0x1203 + i * 4] = 0x24; }
			PutCall(0x1200 + 36, 0x1400);
			im[0x1200 + 41] = 0x83; im[0x1200 + 42] = 0xC4; im[0x1200 + 43] = 0x24; im[0x1200 + 44] = 0xC3;
			for (int i = 0; i < 16; ++i) im[0x1300 + i] = (uint8_t)(0x55 + i);   // ordinary code-like bytes
		}
		ChiefObserver::Attach(nullptr);
		ChiefObserver::Initialize();
		std::string log = ReadFile(kLog);
		EXPECT(Count(log, "hook_target: update") == 1, "default hook target is cCreatureCitizen::Update");
		EXPECT(UDet::attached_address == baseAddress + 0x1000, "detour attached at the ModAPI table address (base + offset)");
		EXPECT(Det::attached_address == 0, "the ForwardWalkTree thunk is NOT hooked");
		EXPECT(Count(log, "DetourAttach OK on cCreatureCitizen::Update") == 1, "attach logged");
		EXPECT(Count(log, "first bytes of cCreatureCitizen::Update") == 1, "bytes recorded in the log");
		EXPECT(Count(log, "UPDATE_DUMP: 1024 bytes") == 1 && Count(log, "UPDATE_DUMP +0x") == 16, "Update dump written (16 lines of 64 bytes)");
		EXPECT(Count(log, "THUNK_CANDIDATE") == 1, "exactly one forwarder candidate (the fake non-forwarder and the out-of-image call are ignored)");
		EXPECT(Count(log, "call at Update+0x040") == 1 && Count(log, "9 x push [esp+..], then call") == 1, "candidate reports its call site and shape");
		EXPECT(Count(log, "module+0x1200, VA@0x400000 = 0x00401200") == 1, "candidate address reported in the 0x400000 convention");
		EXPECT(Count(log, "module+0x1400, VA@0x400000 = 0x00401400") == 1, "forwarded-to function reported too");
		EXPECT(Count(log, "THUNK_SCAN: 1 candidate(s) found") == 1, "scan summary");

		Simulator::cGameNounManager* mgr = Simulator::cGameNounManager::Get();
		Simulator::cTribe tribe;
		Simulator::cCreatureCitizen chief, other1, other2;
		tribe.mpLeader.p = static_cast<Simulator::cCreatureBase*>(&chief);
		mgr->mpPlayerTribe = &tribe;
		std::vector<Rec> expected;
		auto Upd = [&](Simulator::cCreatureCitizen* c, int dt) { UDet::detoured_function(c, dt); expected.push_back({ c, dt }); };
		Win().tick = 1000;
		for (int i = 0; i < 100; ++i) { Upd(&other1, 16); Upd(&other2, 17); Upd(&chief, 16); }
		log = ReadFile(kLog);
		EXPECT(origCalls.size() == 300, "original Update executed on every call (300/300)");
		bool same = origCalls.size() == expected.size();
		for (size_t i = 0; same && i < origCalls.size(); ++i) same = origCalls[i].self == expected[i].self && origCalls[i].dt == expected[i].dt;
		EXPECT(same, "original received the same object and delta time every time");
		EXPECT(Count(log, "CHIEF_DETECTED") == 1, "chief detected once");
		EXPECT(Count(log, "matchRaw=0 matchCitizen=1") == 1, "the citizen pointer matches (this is a cCreatureCitizen*)");
		EXPECT(Count(log, "MISMATCH rawLeader") == 1, "raw vs citizen pointer difference reported once");
		EXPECT(Count(log, "TRIBE appeared") == 1 && Count(log, "LEADER appeared") == 1, "tribe and leader appearance logged");
		Win().tick = 12000;
		Upd(&other1, 16);
		log = ReadFile(kLog);
		EXPECT(Count(log, "STATS hook=update calls=301") == 1, "statistics carry the hook name and counts");
		EXPECT(Count(log, "chiefCalls=100") == 1 && Count(log, "otherCreatures=201") == 1, "chief and other citizens counted separately");
		// Entering Tribal directly = tribe appears later: simulate "no tribe yet" then tribe.
		mgr->mpPlayerTribe = nullptr;
		Upd(&chief, 16);
		log = ReadFile(kLog);
		EXPECT(Count(log, "TRIBE disappeared") == 1, "tribe loss logged");
		EXPECT(origCalls.size() == expected.size(), "original still executed without a tribe");
	}
	else if (scenario == "verified" || scenario == "budget") {
		const bool budget = scenario == "budget";
		std::printf("scenario %s\n", scenario.c_str());
		WriteIni("hook_target=thunk\nthunk_address=0x00401000\nexpected_bytes=" + FakeThunkHex(20) + "\nstats_interval_ms=10000\n" +
			(budget ? "max_event_lines=6\n" : ""));
		ChiefObserver::Attach(nullptr);
		ChiefObserver::Initialize();
		std::string log = ReadFile(kLog);
		EXPECT(Det::attached_address == baseAddress + 0x1000, "detour attached at base + VA - 0x400000");
		EXPECT(Count(log, "verification of expected_bytes (20 configured): OK") == 1, "verification OK logged");
		EXPECT(Count(log, "DetourAttach OK") == 1, "attach logged");
		EXPECT(MsgMgr().listeners.size() == 2, "two mode listeners registered");

		Simulator::cGameNounManager* mgr = Simulator::cGameNounManager::Get();
		Simulator::cTribe tribe;
		Simulator::cCreatureCitizen chief1, chief2, citizenAlso;
		tribe.mpLeader.p = static_cast<Simulator::cCreatureBase*>(&chief1);
		mgr->mpPlayerTribe = &tribe;
		void* chief1Raw = (void*)static_cast<Simulator::cCreatureBase*>(&chief1);
		void* chief1Cit = (void*)&chief1;
		EXPECT(chief1Raw != chief1Cit, "harness: cCreatureBase* differs from cCreatureCitizen* (pointer adjustment)");

		std::vector<CallArgs> expectedCalls;
		auto Call = [&](void* creature) {
			CallHook(creature);
			expectedCalls.push_back(CallArgs(1.5f, 2.5, (void*)0x11, creature, (void*)0x33, (void*)0x44, (void*)0x55, (void*)0x66));
		};

		if (!budget) {
			Win().tick = 1000;
			for (int i = 0; i < 50; ++i) Call((void*)(uintptr_t)(0x10000 + i * 0x40));   // other creatures
			for (int i = 0; i < 200; ++i) Call(chief1Raw);                               // the chieftain
			log = ReadFile(kLog);
			EXPECT(g_originalCalls.size() == 250, "original executed on every call (250/250)");
			EXPECT(g_originalCalls == expectedCalls, "original received exactly the original arguments");
			EXPECT(g_returnMismatches == 0, "the detour returned the original's result unchanged on every call");
			EXPECT(Count(log, "CHIEF_DETECTED") == 1, "chief detected once (no log flooding)");
			EXPECT(Count(log, "matchRaw=1 matchCitizen=0") == 1, "detection reports which pointer matched");
			EXPECT(Count(log, "MISMATCH rawLeader") == 1, "raw vs citizen pointer mismatch reported once");

			Win().tick = 12000;
			Call(chief1Raw);
			log = ReadFile(kLog);
			EXPECT(Count(log, "STATS hook=thunk calls=251") == 1, "periodic statistics after the interval");
			EXPECT(Count(log, "chiefCalls=201") == 1, "statistics count chief calls");
			EXPECT(Count(log, "otherCreatures=50") == 1, "statistics count other creatures");

			// Leader replaced (death / promotion).
			tribe.mpLeader.p = static_cast<Simulator::cCreatureBase*>(&chief2);
			Call((void*)static_cast<Simulator::cCreatureBase*>(&chief2));
			log = ReadFile(kLog);
			EXPECT(Count(log, "LEADER changed") == 1, "leader change logged");
			EXPECT(Count(log, "CHIEF_DETECTED") == 2, "new chief detected after the change");
			// The old chief is no longer identified as the chief.
			size_t before = log.size();
			Call(chief1Raw);
			EXPECT(ReadFile(kLog).size() == before, "old chief is silently treated as a normal creature");

			// Leaving the Tribal stage: no player tribe.
			mgr->mpPlayerTribe = nullptr;
			Call((void*)static_cast<Simulator::cCreatureBase*>(&chief2));
			log = ReadFile(kLog);
			EXPECT(Count(log, "TRIBE disappeared") == 1, "tribe disappearance logged");
			EXPECT(Count(log, "LEADER disappeared") == 1, "leader disappearance logged");
			EXPECT(Count(log, "CHIEF_DETECTED") == 2, "no chief detected without a tribe");

			// Re-entering / loading a game with a tribe whose leader pointer is new.
			mgr->mpPlayerTribe = &tribe;
			tribe.mpLeader.p = static_cast<Simulator::cCreatureBase*>(&citizenAlso);
			Call((void*)static_cast<Simulator::cCreatureBase*>(&citizenAlso));
			log = ReadFile(kLog);
			EXPECT(Count(log, "TRIBE appeared") == 2, "tribe appearance logged again on re-entry (first entry + re-entry)");
			EXPECT(Count(log, "CHIEF_DETECTED") == 3, "chief detected again after re-entering");

			// Tribe without leader.
			tribe.mpLeader.p = nullptr;
			Call((void*)0x20000);
			EXPECT(Count(ReadFile(kLog), "LEADER disappeared") == 2, "tribe without leader handled");

			// Null creature argument never matches.
			Call(nullptr);
			EXPECT(g_originalCalls == expectedCalls, "original still received every argument set (null creature included)");

			// Mode logger.
			App::OnModeEnterMessage m; m.params[0] = kGameTribe; m.params[1] = kGameCreature;
			MsgMgr().listeners[0].first->HandleMessage(App::kMsgOnModeEnter, &m);
			EXPECT(Count(ReadFile(kLog), "MODE_ENTER id=0x01654C02 previous=0x01654C01") == 1, "mode enter logged");

			ChiefObserver::Dispose();
			EXPECT(Count(ReadFile(kLog), "FINAL hook=thunk calls=") == 1, "final statistics written");
			std::printf("  total log lines: %d\n", Count(ReadFile(kLog), "\n"));
		}
		else {
			// Event budget: 6 event lines at most, even with endless leader changes.
			Win().tick = 1000;
			for (int i = 0; i < 100; ++i) {
				tribe.mpLeader.p = (i % 2) ? static_cast<Simulator::cCreatureBase*>(&chief1) : static_cast<Simulator::cCreatureBase*>(&chief2);
				Call((void*)static_cast<Simulator::cCreatureBase*>(&chief1));
			}
			Win().tick = 20000;
			Call((void*)0x20000);
			std::string l = ReadFile(kLog);
			int events = Count(l, "TRIBE ") + Count(l, "LEADER ") + Count(l, "CHIEF_DETECTED") + Count(l, "MISMATCH rawLeader") + Count(l, "MODE_");
			EXPECT(events <= 6, "event lines never exceed max_event_lines");
			EXPECT(Count(l, "suppressedEventLines=") >= 1 && l.find("suppressedEventLines=0") == std::string::npos, "suppressed events are reported in the statistics");
			EXPECT(g_originalCalls.size() == 101, "original executed on every call");
		}
	}
	else {
		std::printf("unknown scenario\n");
		return 2;
	}
	std::printf("%d checks, %d failed\n", g_total, g_fail);
	return g_fail == 0 ? 0 : 1;
}
