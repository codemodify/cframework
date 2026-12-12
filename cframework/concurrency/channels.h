#ifndef cframework_concurrency_channels_h
#define cframework_concurrency_channels_h

//
// cframework/concurrency/channels: Go-style passing of data between threads.
// design.md section 12 ("Channel"); under-the-hood.md section 5.
//
//		DefineChannel(Lookup);									// next to the type: LookupChannelNew, ...
//
//		ChannelRef lookups = LookupChannelNew(allocator, 16);	// carries Lookup references, holds up to 16
//		LookupChannelSend(lookups, &lookup);					// lookup is nil on this side from here on
//
//		LookupRef lookup;										// on the worker thread
//		while (LookupChannelReceive(lookups, &lookup) == nil) { ... }
//
// Sending hands over ownership: the sender's reference becomes nil, so only one thread can reach a message.
// Channels carry references, not copies; a channel checks every message has the size of the type it was made for.
// Capacity 0 means hand-over: a send waits until a receiver takes the message. FIFO; any number of senders and
// receivers. Go's closing rules: receivers get the remaining messages, then channels.ErrClosed; sending on a closed
// channel or closing twice panics; a channel must be empty when deleted (close, drain, delete). A timeout of 0
// means "try". No select: waiting on several things at once is the event loop's job.
//

#include <cframework/memory>
#include <cframework/types>

typedef struct Channel Channel;
DefineRef(Channel);

cframeworkDeclarePackageError(channels, ErrClosed);	 // the channel is closed and every message has been received

ChannelRef cframeworkNewChannel(AllocatorRef allocator, usize messageSize, usize capacity, AllocationSiteRefMC site);
void cframeworkChannelSend(ChannelRef channel, pointer message, usize messageSize);
[[nodiscard]] error cframeworkChannelSendTimeout(ChannelRef channel, pointer message, usize messageSize, Duration timeout);
[[nodiscard]] error cframeworkChannelReceive(ChannelRef channel, pointer message, usize messageSize);
[[nodiscard]] error cframeworkChannelReceiveTimeout(ChannelRef channel, pointer message, usize messageSize, Duration timeout);

// for RunOn; the worker pool is cframework/concurrency/workers
typedef struct WorkerPool WorkerPool;
DefineRef(WorkerPool);
typedef void (*WorkCode)(pointer context);	// runs on a pool thread; may block
[[nodiscard]] error cframeworkWorkerPoolRun(WorkerPoolRef pool, WorkCode work, pointer context, usize contextSize, ChannelRef finished);

// `DefineChannel(Lookup);`, next to the type and its DefineRef, makes the calls for channels of Lookup references:
//
//		ChannelRef LookupChannelNew(AllocatorRef allocator, usize capacity)	   // holds up to `capacity`; nil: out of memory
//		void LookupChannelSend(ChannelRef channel, LookupRefRef message)	   // waits while full; the message becomes nil
//		error LookupChannelSendTimeout(ChannelRef channel, LookupRefRef message, Duration timeout)
//											// nil or errors.Timeout; the message becomes nil only on success
//		error LookupChannelReceive(ChannelRef channel, LookupRefRef message)  // waits while empty: nil, or
//											// channels.ErrClosed with the message nil
//		error LookupChannelReceiveTimeout(ChannelRef channel, LookupRefRef message, Duration timeout)
//											// nil, errors.Timeout or channels.ErrClosed; the message is nil on an error
//		error LookupChannelRunOn(WorkerPoolRef pool, WorkCode work, LookupRefRef context, ChannelRef finished)
//											// runs `work` on the pool, then sends the context on `finished`; see workers
//
// Each call checks the channel was made for Lookup.
#define DefineChannel(T)                                                                                                                        \
	[[maybe_unused]] static inline ChannelRef T##ChannelNew(AllocatorRef allocator, usize capacity) {                                           \
		return cframeworkNewChannel(allocator, sizeof(T), capacity, cframeworkPackageSite(#T "ChannelNew"));                                    \
	}                                                                                                                                           \
	[[maybe_unused]] static inline void T##ChannelSend(ChannelRef channel, T** message) { cframeworkChannelSend(channel, message, sizeof(T)); } \
	[[nodiscard, maybe_unused]] static inline error T##ChannelSendTimeout(ChannelRef channel, T** message, Duration timeout) {                  \
		return cframeworkChannelSendTimeout(channel, message, sizeof(T), timeout);                                                              \
	}                                                                                                                                           \
	[[nodiscard, maybe_unused]] static inline error T##ChannelReceive(ChannelRef channel, T** message) {                                        \
		return cframeworkChannelReceive(channel, message, sizeof(T));                                                                           \
	}                                                                                                                                           \
	[[nodiscard, maybe_unused]] static inline error T##ChannelReceiveTimeout(ChannelRef channel, T** message, Duration timeout) {               \
		return cframeworkChannelReceiveTimeout(channel, message, sizeof(T), timeout);                                                           \
	}                                                                                                                                           \
	[[nodiscard, maybe_unused]] static inline error T##ChannelRunOn(WorkerPoolRef pool, WorkCode work, T** context, ChannelRef finished) {      \
		return cframeworkWorkerPoolRun(pool, work, context, sizeof(T), finished);                                                               \
	}                                                                                                                                           \
	static_assert(true)

// the size of the type the channel carries references to, for blocks that send on channels they are given
usize cframeworkChannelMessageSize(ChannelRef channel);

// for the event loop's channel watches: `wake` runs on every send and on closing, on the sending or closing thread,
// under the channel's lock, so it must only wake the loop. nil stops it; once that returns, `wake` runs no more.
void cframeworkChannelOnSend(ChannelRef channel, void (*wake)(pointer context), pointer context);

void cframework_channels_Close(ChannelRef channel);			// no more sends; receivers get what is left
void cframework_channels_Delete(ChannelRefRef channel);		// must be empty, with nobody waiting or watching; sets the reference to nil

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_channels_<Name> above is called or read as channels.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_channels_Close)* Close;
	typeof(cframework_channels_Delete)* Delete;
	error ErrClosed;
} cframeworkChannelsPackage;

[[maybe_unused]] static cframeworkChannelsPackage const channels = {
	.Close = cframework_channels_Close,
	.Delete = cframework_channels_Delete,
	.ErrClosed = &cframework_channels_ErrClosed,
};

#endif
