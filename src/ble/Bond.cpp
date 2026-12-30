#include "Bond.h"
#include <Directory.h>
#include <Entry.h>
#include <Path.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>

namespace Bluetooth {
// Older input servers recursively watch the bond directory. A temporary
// file renamed inside that tree can leave a stale PathMonitor entry.
// Let the kit create its record in a private sibling, then move the
// completed record into the store in one operation on the same volume.
status_t SaveRadioBond(const char* directory, const uint8 local[6], const uint8 peer[6], uint8 type,
    const LELegacyBondKey& bond)
{
	if (mkdir(directory, 0700) != 0 && errno != EEXIST)
		return errno;
	struct stat info;
	if (lstat(directory, &info) != 0)
		return errno;
	if (!S_ISDIR(info.st_mode) || info.st_uid != geteuid() || (info.st_mode & 0077))
		return B_PERMISSION_DENIED;

	char stage[B_PATH_NAME_LENGTH];
	int n = snprintf(stage, sizeof(stage), "%s.airMesh.XXXXXX", directory);
	if (n < 0 || size_t(n) >= sizeof(stage))
		return B_NAME_TOO_LONG;
	if (!mkdtemp(stage))
		return errno;
	status_t status = SaveLEBond(stage, local, 0, peer, type, bond);
	if (status == B_OK) {
		BDirectory source(stage);
		BEntry record;
		status = source.GetNextEntry(&record);
		if (status == B_OK) {
			BDirectory destination(directory);
			status = destination.InitCheck();
			if (status == B_OK)
				status = record.MoveTo(&destination, nullptr, true);
			if (status != B_OK)
				record.Remove();
		}
	}
	rmdir(stage);
	return status;
}
}
