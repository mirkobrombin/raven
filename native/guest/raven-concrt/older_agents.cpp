// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// Agents of programs built before 2015. Theirs are smaller than those of the later headers, so what msvcp100.dll, msvcp110.dll and msvcp120.dll
// put in a program's object is the address of one of these.

#include "engine.h"

#include <agents.h>

#include <memory>
#include <new>
#include <utility>
#include <vector>

using namespace Concurrency;

#define OLDER extern "C" __declspec(dllexport)

namespace {

// What a program built with Visual C++ 2010 links to an agent: its functions stand as here, one fewer than in later headers.
class OlderBlock {
public:
	virtual ~OlderBlock() = default;
	virtual message_status propagate(message<agent_status> *, ISource<agent_status> *) = 0;
	virtual message_status send(message<agent_status> *, ISource<agent_status> *) = 0;
	virtual void link_source(ISource<agent_status> *) = 0;
	virtual void unlink_source(ISource<agent_status> *) = 0;
	virtual void unlink_sources() = 0;
};

// Such a block as the source of today sees it.
class LinkedBlock : public ITarget<agent_status> {
public:
	LinkedBlock(ITarget<agent_status> *block, ISource<agent_status> *port, LinkedBlock *next)
		: block(block), next(next), older(reinterpret_cast<OlderBlock *>(block)), port(port) {}
	message_status propagate(message<agent_status> *told, ISource<agent_status> *) override
	{
		return older->propagate(told, port);
	}
	message_status send(message<agent_status> *told, ISource<agent_status> *) override
	{
		return older->send(told, port);
	}
	bool supports_anonymous_source() override
	{
		return true;
	}

	ITarget<agent_status> *const block;
	LinkedBlock *const next;

protected:
	void link_source(ISource<agent_status> *) override
	{
		older->link_source(port);
	}
	void unlink_source(ISource<agent_status> *) override
	{
		older->unlink_source(port);
	}
	void unlink_sources() override
	{
		older->unlink_sources();
	}

private:
	OlderBlock *const older;
	ISource<agent_status> *const port;
};
