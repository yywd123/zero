#pragma once

namespace zero::TimeUnit {

typedef enum {
	DAYS,
	HOURS,
	MINUTE,
	SECONDS,
	MILLISECONDS,
	MICROSECONDS,
	NANOSECONDS
} Unit;

uint64_t
convert(Unit inputUnit, uint64_t time, Unit outputUnit);

}	 // namespace zero::TimeUnit