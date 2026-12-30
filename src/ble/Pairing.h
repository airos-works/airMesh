#pragma once
#include <LEPairingSession.h>

namespace Bluetooth {
class PairingListener;

class RadioLink {
public:
	RadioLink() = default;
	RadioLink(const RadioLink&) = delete;
	RadioLink& operator=(const RadioLink&) = delete;
	~RadioLink();

	LEPairingResult PairRadio(uint32 pin, int32 hci, const uint8 local[6],
		const uint8 peer[6], uint8 type, const BMessenger* progress);

private:
	PairingListener* fListener = nullptr;
	int32 fHciID = -1;
};

status_t EnterPasskey(uint32 pin, int socket, const uint8 local[6], uint8 localType,
	const uint8 peer[6], uint8 type, uint8 key[16], uint8* distribution,
	uint8* size, const BMessenger* progress, char* message, size_t capacity);
}
