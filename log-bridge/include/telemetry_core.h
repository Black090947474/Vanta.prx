/* Platform-free core of the opt-in debug logging: redaction and the Discord
 * webhook request body. No PS4 SDK here, so it is unit-tested on a PC.
 * The PS4 glue (config, HTTP) lives in telemetry_ps4.c. */
#ifndef VANTA_TELEMETRY_CORE_H
#define VANTA_TELEMETRY_CORE_H

#include <stddef.h>

/* Removes HWID, keys, codes, e-mail and IPs from one log line, in place-safe
 * form: writes into out (size cap), returns the new length. Safe if the line
 * holds none of them. */
size_t vanta_redact_line(const char *line, char *out, size_t out_size);

/* Runs redaction over a whole buffer, line by line. */
size_t vanta_redact(const char *text, size_t len, char *out, size_t out_size);

/* Builds the multipart/form-data body for a Discord webhook file upload.
 * boundary is any random ascii token. Returns body length, or 0 if it would
 * not fit. content_type_out gets the matching header value. */
size_t vanta_build_webhook_body(const char *boundary, const char *filename,
                                const char *json_payload,
                                const char *file_data, size_t file_len,
                                char *out, size_t out_size);

#endif
