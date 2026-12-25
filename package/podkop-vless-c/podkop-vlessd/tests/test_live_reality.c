#include "../src/vless.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    const char *url_path = getenv("VLESS_BENCH_URL");
    if (!url_path || !url_path[0]) url_path = "vless-bench.url";
    FILE *f = fopen(url_path, "r");
    if (!f) { perror("fopen"); return 1; }
    char url[1024];
    if (!fgets(url, sizeof(url), f)) { fclose(f); return 1; }
    fclose(f);
    url[strcspn(url, "\r\n")] = 0;

    vless_outbound_cfg cfg;
    int rc = vless_parse_url(url, &cfg);
    if (rc != 0) { printf("parse_url failed: %d\n", rc); return 2; }
    printf("Parsed VLESS config OK (port=%u, reality=%d, vision=%d)\n",
           cfg.port, cfg.tls.is_reality, cfg.use_vision);

    const char *target = "cp.cloudflare.com";
    vless_conn vc;
    rc = vless_connect(&vc, &cfg, 2, (const uint8_t *)target, (uint8_t)strlen(target), 80, 10000);
    if (rc != 0) { printf("vless_connect failed: %d\n", rc); return 3; }
    printf("REALITY handshake OK! negotiated cipher=0x%04x\n", vc.tls.cipher);

    const char *req = "GET /generate_204 HTTP/1.1\r\nHost: cp.cloudflare.com\r\nConnection: close\r\n\r\n";
    ssize_t wn = vless_write(&vc, (const uint8_t *)req, strlen(req));
    if (wn < 0) { printf("vless_write failed\n"); vless_close(&vc); return 4; }

    uint8_t resp[1024];
    ssize_t rn = vless_read(&vc, resp, sizeof(resp) - 1);
    if (rn <= 0) { printf("vless_read failed: %zd\n", rn); vless_close(&vc); return 5; }
    resp[rn] = 0;
    /* Print only first status line */
    char *eol = strstr((char *)resp, "\r\n");
    if (eol) *eol = 0;
    printf("HTTP response over VLESS+REALITY+Vision: %s (bytes=%zd)\n", (char *)resp, rn);
    vless_close(&vc);
    return 0;
}
