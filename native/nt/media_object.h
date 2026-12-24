#pragma once

#include "child_process.h"
#include "objects.h"

namespace raven {

// What the handles of raven_media.h stand for: a file that is read or made. GStreamer works on threads of the host, so guest threads that
// wait for its news do not wait for each other.
class MediaObject : public KernelObject {
public:
	const HostWait working;
};

}
