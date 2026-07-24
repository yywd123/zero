#include <utils/encoding.h>

int encoding_ucs2_to_utf8(const uint16_t *in, int in_len, char *out, int out_cap) {
	if(!in || in_len <= 0) return 0;

	int wp = 0;
	for(int i = 0; i < in_len; ++i) {
		uint32_t cp = in[i];

		if(cp >= 0xD800 && cp <= 0xDFFF) {
			if(cp >= 0xDC00) return -1;
			if(i + 1 >= in_len) return -1;
			uint16_t trail = in[i + 1];
			if(trail < 0xDC00 || trail > 0xDFFF) return -1;
			cp = 0x10000 + ((cp - 0xD800) << 10) + (trail - 0xDC00);
			++i;
		}

		int need;
		if(cp < 0x80) {
			need = 1;
		} else if(cp < 0x800) {
			need = 2;
		} else if(cp < 0x10000) {
			need = 3;
		} else if(cp < 0x110000) {
			need = 4;
		} else {
			return -1;
		}
		if(wp > INT32_MAX - need) return -1;

		if(out) {
			if(out_cap < 0 || wp > out_cap - need) return -1;

			if(need == 1) {
				out[wp] = (char)cp;
			} else if(need == 2) {
				out[wp]     = 0xC0 | (cp >> 6);
				out[wp + 1] = 0x80 | (cp & 0x3F);
			} else if(need == 3) {
				out[wp]     = 0xE0 | (cp >> 12);
				out[wp + 1] = 0x80 | ((cp >> 6) & 0x3F);
				out[wp + 2] = 0x80 | (cp & 0x3F);
			} else {
				out[wp]     = 0xF0 | (cp >> 18);
				out[wp + 1] = 0x80 | ((cp >> 12) & 0x3F);
				out[wp + 2] = 0x80 | ((cp >> 6) & 0x3F);
				out[wp + 3] = 0x80 | (cp & 0x3F);
			}
		}

		wp += need;
	}
	return wp;
}
