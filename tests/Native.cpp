// Run on air/OS. Uses a local socket pair as a tag's SMP channel.
#include "ble/Pairing.h"
#include "ble/Bond.h"
#include <Directory.h>
#include <Entry.h>
#include <sys/stat.h>
#include <string>
#include <LELegacyPairingCrypto.h>
#include <MobileKit.h>
#include <Application.h>
#include <cassert>
#include <sys/socket.h>
#include <unistd.h>
#include <thread>

using namespace Bluetooth;

static void testPair(bool correct)
{
	int f[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, f) == 0);
	const uint8 local[] = { 1, 2, 3, 4, 5, 6 }, peer[] = { 10, 11, 12, 13, 14, 0xc0 };
	uint8 expected[16] { };
	std::thread radio([&] {
		uint8 request[7];
		const uint8 response[] = { 2, 0, 0, 5, 16, 0, 3 };
		assert(recv(f[1], request, 7, MSG_WAITALL) == 7);
		assert(request[1] == 2 && request[3] == 5);
		assert(send(f[1], response, 7, 0) == 7);
		uint8 confirm[17], random[17];
		const uint8 pin[16] = { 0x40, 0xe2, 0x01 }; // fixture code 123456
		const uint8 nonce[17] = { 4, 4, 6, 8, 1, 2, 50, 7, 2 };
		assert(recv(f[1], confirm, 17, MSG_WAITALL) == 17 && confirm[0] == 3);
		uint8 reply[17] = { 3 };
		assert(LELegacyConfirm(pin, nonce + 1, request, response, 0, local, 1, peer, reply + 1));
		assert(send(f[1], reply, 17, 0) == 17);
		assert(recv(f[1], random, 17, MSG_WAITALL) == 17 && random[0] == 4);
		uint8 remote[16];
		assert(LELegacyConfirm(pin, random + 1, request, response, 0, local, 1, peer, remote));
		assert((memcmp(remote, confirm + 1, 16) == 0) == correct);
		assert(LELegacyShortTermKey(pin, nonce + 1, random + 1, expected));
		assert(send(f[1], nonce, 17, 0) == 17);
	});
	uint8 result[16], dist, size;
	char detail[256];
	status_t status = EnterPasskey(correct ? 123456 : 123455, f[0], local, 0, peer, 1, result,
	    &dist, &size, nullptr, detail, sizeof(detail));
	radio.join();
	if (correct)
		assert(status == B_OK && !memcmp(expected, result, 16) && dist == 3 && size == 16);
	else
		assert(status != B_OK && dist == 0 && size == 0);
	close(f[0]);
	close(f[1]);
}

// Isolate the test from the system bond store. Replacing the same peer
// must preserve the kit format and leave no temporary files or folders.
static void testBond()
{
	char temp[] = "/tmp/airMesh-test-XXXXXX";
	assert(mkdtemp(temp));
	std::string path = std::string(temp) + "/bonds";
	const uint8 local[] = { 1, 2, 3, 4, 5, 6 }, peer[] = { 10, 11, 12, 13, 14, 0xc0 };
	LELegacyBondKey record { };
	record.hasLongTermKey = true;
	record.keySize = 16;
	for (int i = 1; i <= 6; ++i) {
		record.longTermKey[0] = i;
		assert(SaveRadioBond(path.c_str(), local, peer, 1, record) == B_OK);
		LELegacyBondKey saved { };
		assert(LoadLEBond(path.c_str(), local, 0, peer, 1, saved) == B_OK);
		assert(saved.longTermKey[0] == i && saved.keySize == 16);
	}
	assert(chmod(path.c_str(), 0755) == 0);
	assert(SaveRadioBond(path.c_str(), local, peer, 1, record) == B_PERMISSION_DENIED);
	assert(chmod(path.c_str(), 0700) == 0);
	BDirectory dir(path.c_str());
	BEntry entry;
	assert(dir.CountEntries() == 1 && dir.GetNextEntry(&entry) == B_OK);
	assert(entry.Remove() == B_OK);
	assert(rmdir(path.c_str()) == 0 && rmdir(temp) == 0);
}

int main(int argc, char** argv)
{
	assert(argc == 2);
	BApplication app("application/x-vnd.airOS-airMesh-tests");
	entry_ref ref;
	assert(get_ref_for_path(argv[1], &ref) == B_OK && BMobileKit::SupportsMobileView(ref));
	puts("Mobile Kit declaration verified");
	testBond();
	puts("Bond creation, replacement and permissions verified");
	testPair(true);
	testPair(false);
	puts("Passkey exchange accepted the matching code and rejected a mismatch");
}
