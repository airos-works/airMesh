/*
 * Copyright 2026, Haiku, Inc.
 * Distributed under the terms of the MIT License.
 */

#include <LEPairingSession.h>

#include <LEBondStore.h>
#include <LEAttributeClient.h>
#include "Pairing.h"
#include "Bond.h"
#include <LELegacyPairingCrypto.h>
#include <LELegacyPairingClient.h>
#include <LELog.h>
#include <bluetooth/L2CAP/btL2CAP.h>
#include <bluetoothserver_p.h>

#include <Autolock.h>
#include <Locker.h>
#include <Looper.h>
#include <Message.h>
#include <Messenger.h>
#include <OS.h>

#include <deque>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>


namespace Bluetooth {

#define LOG(level, format, args...) LELog(level, "pair", format, ##args)

// How long the peer may take to answer a connection attempt. A peripheral in
// pairing mode advertises every few tens of milliseconds.
static const bigtime_t kConnectTimeout = 20000000;
static const bigtime_t kEncryptTimeout = 10000000;

struct LinkEvent {
	uint32 what;
	status_t status;
};


static void
ClearSecret(void* data, size_t length)
{
	volatile uint8* bytes = (volatile uint8*)data;
	while (length-- > 0)
		*bytes++ = 0;
}


struct ScopedBondKey : public LELegacyBondKey {
	ScopedBondKey() { memset(this, 0, sizeof(*this)); }
	~ScopedBondKey() { ClearSecret(this, sizeof(*this)); }
};


static const char*
StatusText(status_t status)
{
	// Link notices carry either a Haiku error or a raw HCI status (< 0x100).
	if (status > 0 && status < 0x100) {
		static char buffer[64];
		const char* name;
		switch (status) {
			case 0x02: name = "unknown connection"; break;
			case 0x05: name = "authentication failure"; break;
			case 0x06: name = "PIN or key missing"; break;
			case 0x08: name = "connection timeout"; break;
			case 0x0c: name = "command disallowed"; break;
			case 0x13: name = "remote user terminated connection"; break;
			case 0x16: name = "connection terminated by local host"; break;
			case 0x22: name = "LMP/LL response timeout"; break;
			case 0x3b: name = "unacceptable connection parameters"; break;
			case 0x3d: name = "MIC failure"; break;
			case 0x3e: name = "connection failed to be established"; break;
			default: name = "HCI error"; break;
		}
		snprintf(buffer, sizeof(buffer), "%s (HCI %#x)", name, (int)status);
		return buffer;
	}
	return strerror(status);
}


static const char*
EventName(uint32 what)
{
	switch (what) {
		case BT_MSG_LE_CONNECTING: return "connecting";
		case BT_MSG_LE_CONNECTED: return "connected";
		case BT_MSG_LE_CONNECT_FAILED: return "connect failed";
		case BT_MSG_LE_DISCONNECTED: return "disconnected";
		case BT_MSG_LE_ENCRYPTED: return "encrypted";
		case BT_MSG_LE_ENCRYPTION_FAILED: return "encryption failed";
		default: return "?";
	}
}


static void
SetDetail(LEPairingResult& result, const char* format, ...)
{
	va_list args;
	va_start(args, format);
	vsnprintf(result.detail, sizeof(result.detail), format, args);
	va_end(args);
}


class PairingListener : public BLooper {
public:
	PairingListener()
		:
		BLooper("LE pairing listener"),
		fLock("LE pairing events"),
		fSemaphore(create_sem(0, "LE pairing events")),
		fDisconnected(false),
		fDisconnectStatus(B_OK)
	{
	}

	~PairingListener()
	{
		if (fSemaphore >= 0)
			delete_sem(fSemaphore);
	}

	bool IsReady() const { return fSemaphore >= 0; }

	void MessageReceived(BMessage* message) override
	{
		switch (message->what) {
			case BT_MSG_LE_CONNECTING:
			case BT_MSG_LE_CONNECTED:
			case BT_MSG_LE_CONNECT_FAILED:
			case BT_MSG_LE_DISCONNECTED:
			case BT_MSG_LE_ENCRYPTED:
			case BT_MSG_LE_ENCRYPTION_FAILED:
			{
				LinkEvent event = { message->what, B_ERROR };
				message->FindInt32("status", &event.status);
				LOG(event.what == BT_MSG_LE_CONNECTING ? LE_LOG_DEBUG
						: LE_LOG_INFO, "link event: %s (%s)",
					EventName(event.what), StatusText(event.status));
				BAutolock lock(&fLock);
				if (lock.IsLocked()) {
					if (event.what == BT_MSG_LE_DISCONNECTED) {
						fDisconnected = true;
						fDisconnectStatus = event.status;
					}
					fEvents.push_back(event);
					release_sem(fSemaphore);
				}
				break;
			}
			default:
				BLooper::MessageReceived(message);
		}
	}

	status_t WaitFor(uint32 success, LinkEvent& event, bigtime_t timeout)
	{
		bigtime_t deadline = system_time() + timeout;
		for (;;) {
			status_t status = acquire_sem_etc(fSemaphore, 1,
				B_ABSOLUTE_TIMEOUT, deadline);
			if (status != B_OK)
				return status;
			BAutolock lock(&fLock);
			if (!lock.IsLocked() || fEvents.empty())
				return B_ERROR;
			event = fEvents.front();
			fEvents.pop_front();
			if (event.what == success)
				return event.status;
			if (event.what == BT_MSG_LE_CONNECT_FAILED
				|| event.what == BT_MSG_LE_DISCONNECTED
				|| event.what == BT_MSG_LE_ENCRYPTION_FAILED)
				return event.status == B_OK ? B_ERROR : event.status;
		}
	}

	bool Disconnected(status_t* reason)
	{
		BAutolock lock(&fLock);
		if (reason != NULL)
			*reason = fDisconnectStatus;
		return fDisconnected;
	}

private:
	BLocker fLock;
	sem_id fSemaphore;
	std::deque<LinkEvent> fEvents;
	bool fDisconnected;
	status_t fDisconnectStatus;
};


static status_t
SendRequest(BMessenger& server, BMessage& request)
{
	BMessage reply;
	status_t status = server.SendMessage(&request, &reply, 5000000, 5000000);
	if (status != B_OK) {
		LOG(LE_LOG_ERROR, "Bluetooth server did not answer request %.4s: %s",
			(const char*)&request.what, strerror(status));
		return status;
	}
	int32 operationStatus;
	return reply.FindInt32("status", &operationStatus) == B_OK
		? operationStatus : B_BAD_DATA;
}


static void
SetStage(LEPairingResult& result, LEPairingStage stage,
	const BMessenger* progress, const char* detail = NULL)
{
	result.stage = stage;
	if (progress != NULL && progress->IsValid()) {
		BMessage message(LE_PAIRING_PROGRESS_MESSAGE);
		message.AddInt32("stage", stage);
		if (detail != NULL)
			message.AddString("detail", detail);
		progress->SendMessage(&message);
	}
}


static status_t
ControlLink(BMessenger& server, uint32 what, int32 hciID,
	const BMessenger* listener)
{
	BMessage request(what);
	request.AddInt32("hci_id", hciID);
	if (listener != NULL)
		request.AddMessenger("listener", *listener);
	return SendRequest(server, request);
}


// Asks the server for a connection; retries while another client (for
// example the input add-on reconnecting a mouse) holds the link to the peer.
static status_t
RequestConnection(BMessenger& server, int32 hciID, PairingListener* listener,
	const uint8 address[6], uint8 addressType, bigtime_t busyTimeout,
	const uint16* parameters = NULL)
{
	bigtime_t deadline = system_time() + busyTimeout;
	for (;;) {
		BMessage request(BT_MSG_LE_CONNECT);
		request.AddInt32("hci_id", hciID);
		request.AddMessenger("listener", BMessenger(listener));
		request.AddData("address", B_RAW_TYPE, address, 6);
		request.AddUInt8("address_type", addressType);
		if (parameters != NULL) {
			request.AddUInt16("interval_min", parameters[0]);
			request.AddUInt16("interval_max", parameters[1]);
			request.AddUInt16("latency", parameters[2]);
			request.AddUInt16("timeout", parameters[3]);
		}
		status_t status = SendRequest(server, request);
		if (status != B_BUSY || system_time() > deadline)
			return status;
		LOG(LE_LOG_INFO, "LE link busy (another client); retrying");
		snooze(500000);
	}
}


static status_t
OpenSMPChannel(const uint8 peerAddress[6], int& smpSocket)
{
	smpSocket = socket(AF_BLUETOOTH, SOCK_SEQPACKET, BLUETOOTH_PROTO_L2CAP);
	if (smpSocket < 0)
		return errno;
	timeval sendTimeout = { 10, 0 };
	if (setsockopt(smpSocket, SOL_SOCKET, SO_SNDTIMEO, &sendTimeout,
			sizeof(sendTimeout)) != 0)
		return errno;
	sockaddr_l2cap peer = {};
	peer.l2cap_len = sizeof(peer);
	peer.l2cap_family = AF_BLUETOOTH;
	peer.l2cap_psm = B_L2CAP_LE_SMP_CID;
	memcpy(peer.l2cap_bdaddr.b, peerAddress, 6);
	// The kernel registers the link when it sees the controller's event,
	// which can trail the server's notice slightly.
	status_t status = B_ERROR;
	for (int attempt = 0; attempt < 10; attempt++) {
		if (connect(smpSocket, (const sockaddr*)&peer, sizeof(peer)) == 0)
			return B_OK;
		status = errno;
		if (status != ENETUNREACH && status != EHOSTUNREACH)
			break;
		snooze(100000);
	}
	return status;
}


static void
CloseRadio(PairingListener* listener, int32 hciID, bool connected)
{
	if (connected && !listener->Disconnected(NULL)) {
		BMessenger server(BLUETOOTH_SIGNATURE);
		BMessenger target(listener);
		ControlLink(server, BT_MSG_LE_DISCONNECT, hciID, &target);
		LinkEvent ignored;
		listener->WaitFor(BT_MSG_LE_DISCONNECTED, ignored, 3000000);
	}
	if (listener->Lock())
		listener->Quit();
}


RadioLink::~RadioLink()
{
	if (fListener != nullptr)
		CloseRadio(fListener, fHciID, true);
}


LEPairingResult
RadioLink::PairRadio(uint32 pin, int32 hciID, const uint8 localAddress[6],
	const uint8 peerAddress[6], uint8 peerAddressType,
	const BMessenger* progress)
{
	LEPairingResult result = {};
	result.status = B_BAD_VALUE;
	result.stage = LE_PAIRING_CONNECT;
	result.hidStatus = B_NO_INIT;
	if (fListener || pin > 999999 || hciID < 0 || localAddress == NULL || peerAddress == NULL
		|| peerAddressType > 1) {
		SetDetail(result, "Invalid pairing request.");
		return result;
	}

	char peerText[18], localText[18];
	LOG(LE_LOG_INFO, "=== pairing %s (address type %u) from adapter %" B_PRId32
		" (%s) ===", LEAddressString(peerAddress, peerText), peerAddressType,
		hciID, LEAddressString(localAddress, localText));

	BMessenger server(BLUETOOTH_SIGNATURE);
	if (!server.IsValid()) {
		result.status = B_NO_INIT;
		SetDetail(result, "The Bluetooth service is not running.");
		LOG(LE_LOG_ERROR, "%s", result.detail);
		return result;
	}
	PairingListener* listener = new PairingListener();
	if (!listener->IsReady() || listener->Run() < B_OK) {
		delete listener;
		result.status = B_NO_MEMORY;
		SetDetail(result, "Out of memory.");
		return result;
	}
	BMessenger listenerMessenger(listener);
	SetStage(result, LE_PAIRING_CONNECT, progress,
		"Waiting for the device to accept the connection");

	int smpSocket = -1;
	bool connected = false;
	char directory[1024];
	ScopedBondKey bond;
	uint8 distribution = 0;
	uint8 keySize = 0;
	LinkEvent event;
	BMessage encrypt(BT_MSG_LE_START_ENCRYPTION);
	uint8 shortTermKey[16] = {};
	bigtime_t started = system_time();

	result.status = RequestConnection(server, hciID, listener, peerAddress,
		peerAddressType, 15000000);
	if (result.status != B_OK) {
		SetDetail(result, "The Bluetooth service refused the connection: %s.",
			StatusText(result.status));
		goto done;
	}
	result.status = listener->WaitFor(BT_MSG_LE_CONNECTED, event,
		kConnectTimeout);
	if (result.status != B_OK) {
		if (result.status == B_TIMED_OUT) {
			SetDetail(result, "The device did not accept a connection within "
				"%d seconds. Make sure it is in pairing mode and close by.",
				(int)(kConnectTimeout / 1000000));
		} else
			SetDetail(result, "Connecting failed: %s.",
				StatusText(result.status));
		ControlLink(server, BT_MSG_LE_CONNECT_CANCEL, hciID,
			&listenerMessenger);
		goto done;
	}
	connected = true;
	LOG(LE_LOG_INFO, "connected after %.1f s",
		(system_time() - started) / 1000000.0);

	result.status = DefaultLEBondDirectory(directory, sizeof(directory));
	if (result.status != B_OK) {
		SetDetail(result, "No settings directory for bonds: %s.",
			strerror(result.status));
		goto done;
	}

	SetStage(result, LE_PAIRING_SMP_SOCKET, progress,
		"Opening the security channel");
	result.status = OpenSMPChannel(peerAddress, smpSocket);
	if (result.status != B_OK) {
		status_t reason;
		if (listener->Disconnected(&reason)) {
			SetDetail(result, "The device dropped the connection before "
				"pairing started: %s.", StatusText(reason));
		} else {
			SetDetail(result, "Could not open the security channel: %s. The "
				"kernel log (syslog, \"l2cap-le\") has details.",
				strerror(result.status));
		}
		goto done;
	}

	SetStage(result, LE_PAIRING_SMP_REQUEST, progress,
		"Exchanging pairing features");
	result.status = EnterPasskey(pin, smpSocket, localAddress, 0,
		peerAddress, peerAddressType, shortTermKey, &distribution,
		&keySize, progress, result.detail, sizeof(result.detail));
	if (result.status != B_OK) {
		status_t reason;
		if (listener->Disconnected(&reason)) {
			SetDetail(result, "The device disconnected during pairing (%s).",
				StatusText(reason));
		}
		goto done;
	}

	SetStage(result, LE_PAIRING_ENCRYPT, progress, "Encrypting the link");
	encrypt.AddInt32("hci_id", hciID);
	encrypt.AddMessenger("listener", listenerMessenger);
	encrypt.AddData("short_term_key", B_RAW_TYPE, shortTermKey, 16);
	ClearSecret(shortTermKey, sizeof(shortTermKey));
	result.status = SendRequest(server, encrypt);
	if (result.status == B_OK) {
		result.status = listener->WaitFor(BT_MSG_LE_ENCRYPTED, event,
			kEncryptTimeout);
	}
	if (result.status != B_OK) {
		SetDetail(result, "Encrypting the link failed: %s.",
			StatusText(result.status));
		goto done;
	}
	result.encrypted = true;

	SetStage(result, LE_PAIRING_KEYS, progress,
		"Receiving the device's keys");
	result.status = LELegacyReceiveResponderKeys(smpSocket, distribution,
		keySize, bond, result.detail, sizeof(result.detail));
	if (result.status != B_OK)
		goto done;
	if (!bond.hasLongTermKey) {
		// Paired for this connection only; the device cannot reconnect.
		result.status = B_NOT_SUPPORTED;
		SetDetail(result, "Radio does not support bonding.");
		goto done;
	} else {
		SetStage(result, LE_PAIRING_SAVE, progress, "Saving the bond");
		result.status = SaveRadioBond(directory, localAddress, peerAddress,
			peerAddressType, bond);
		if (result.status != B_OK) {
			SetDetail(result, "Could not save the bond: %s.",
				strerror(result.status));
			goto done;
		}
		result.bonded = true;
		LOG(LE_LOG_INFO, "bond saved");
	}

	SetStage(result, LE_PAIRING_COMPLETE, progress);
	result.status = B_OK;

done:
	{
		LEPairingStage outcomeStage = result.stage;
		SetStage(result, LE_PAIRING_CLEANUP, progress);
		if (smpSocket >= 0)
			close(smpSocket);
		if (result.status == B_OK) {
			// Keep the authenticated link for GATT. Disconnecting now can
			// race the peripheral while it commits its own bond to flash.
			fListener = listener;
			fHciID = hciID;
		} else
			CloseRadio(listener, hciID, connected);
		result.stage = outcomeStage;
		ClearSecret(shortTermKey, sizeof(shortTermKey));
		if (result.status != B_OK && result.detail[0] == '\0')
			SetDetail(result, "%s", StatusText(result.status));
		LOG(result.status == B_OK ? LE_LOG_INFO : LE_LOG_ERROR,
			"=== pairing %s %s after %.1f s%s%s ===", peerText,
			result.status == B_OK ? "succeeded" : "failed",
			(system_time() - started) / 1000000.0,
			result.detail[0] != '\0' ? ": " : "", result.detail);
	}
	return result;
}

} // namespace Bluetooth
