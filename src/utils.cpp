#include <utils/timeunit.hpp>
#include <utils/logger.hpp>

extern "C" void *memmove(void *dest, const void *src, size_t n) {
	uint8_t *tmp = (uint8_t *)dest;
	const uint8_t *s = (uint8_t *)src;

	if(dest <= src) {
		while(n--)
			*tmp++ = *s++;
	} else {
		tmp += n;
		s += n;
		while(n--)
			*--tmp = *--s;
	}
	return dest;
}

extern "C" void *memcpy(void *dest, const void *src, size_t n) {
	if(dest == src) return dest;
	ASM("cld\n\trep movsb" ::"rdi"(dest), "rsi"(src), "c"(n));
	return dest;
}

extern "C" int memcmp(const void *buf1, const void *buf2, size_t size) {
	size_t i = 0;
	uint8_t *p1 = (uint8_t *)buf1;
	uint8_t *p2 = (uint8_t *)buf2;
	while(*p1++ == *p2++)
		++i;

	if(i != size)
		return 1;

	return 0;
}

extern "C" void *memset(void *p, int data, size_t size) {
	uint8_t *p1 = (uint8_t *)p;
	for(uint64_t i = 0; i < size; ++i) {
		p1[i] = (uint8_t)data;
	}

	return p;
}

namespace zero::TimeUnit {

static inline uint64_t
x(uint64_t a, uint64_t b, uint64_t over) {
	if(a > over) return ~0ull;
	return a * b;
}

uint64_t
convert(Unit inputUnit, uint64_t time, Unit outputUnit) {
	switch(inputUnit) {
		case DAYS: {
			switch(outputUnit) {
				case DAYS: return time;
				case HOURS: return x(time, 24, 384307168202282325);
				case MINUTE: return x(time, 1440, 6405119470038038);
				case SECONDS: return x(time, 86400, 106751991167300);
				case MILLISECONDS: return x(time, 86400000, 106751991167);
				case MICROSECONDS: return x(time, 86400000000, 106751991);
				case NANOSECONDS: return x(time, 86400000000000, 106751);
			}
		} break;
		case HOURS: {
			switch(outputUnit) {
				case DAYS: return time / 24;
				case HOURS: return time;
				case MINUTE: return x(time, 60, 153722867280912930);
				case SECONDS: return x(time, 3600, 2562047788015215);
				case MILLISECONDS: return x(time, 3600000, 2562047788015);
				case MICROSECONDS: return x(time, 3600000000, 2562047788);
				case NANOSECONDS: return x(time, 3600000000000, 2562047);
			}
		} break;
		case MINUTE: {
			switch(outputUnit) {
				case DAYS: return time / 1440;
				case HOURS: return time / 60;
				case MINUTE: return time;
				case SECONDS: return x(time, 60, 153722867280912930);
				case MILLISECONDS: return x(time, 60000, 153722867280912);
				case MICROSECONDS: return x(time, 60000000, 153722867280);
				case NANOSECONDS: return x(time, 60000000000, 153722867);
			}
		} break;
		case SECONDS: {
			switch(outputUnit) {
				case DAYS: return time / 86400;
				case HOURS: return time / 3600;
				case MINUTE: return time / 60;
				case SECONDS: return time;
				case MILLISECONDS: return x(time, 1000, 9223372036854775);
				case MICROSECONDS: return x(time, 1000000, 9223372036854);
				case NANOSECONDS: return x(time, 1000000000, 9223372036);
			}
		} break;
		case MILLISECONDS: {
			switch(outputUnit) {
				case DAYS: return time / 86400000;
				case HOURS: return time / 3600000;
				case MINUTE: return time / 60000;
				case SECONDS: return time / 1000;
				case MILLISECONDS: return time;
				case MICROSECONDS: return x(time, 1000, 9223372036854775);
				case NANOSECONDS: return x(time, 1000000, 9223372036854);
			}
		} break;
		case MICROSECONDS: {
			switch(outputUnit) {
				case DAYS: return time / 86400000000;
				case HOURS: return time / 3600000000;
				case MINUTE: return time / 60000000;
				case SECONDS: return time / 1000000;
				case MILLISECONDS: return time / 1000;
				case MICROSECONDS: return time;
				case NANOSECONDS: return x(time, 1000, 9223372036854775);
			}
		} break;
		case NANOSECONDS: {
			switch(outputUnit) {
				case DAYS: return time / 86400000000000;
				case HOURS: return time / 3600000000000;
				case MINUTE: return time / 60000000000;
				case SECONDS: return time / 1000000000;
				case MILLISECONDS: return time / 1000000;
				case MICROSECONDS: return time / 1000;
				case NANOSECONDS: return time;
			}
		}
	}

	return 0;
}

}	 // namespace zero::TimeUnit

namespace zero::Logger {
SpinLock loggerLock;
}