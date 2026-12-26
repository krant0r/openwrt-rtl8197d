#ifndef PODKOP_MLKEM_H
#define PODKOP_MLKEM_H

#include <stddef.h>
#include <stdint.h>

#define MLKEM768_EK_LEN 1184
#define MLKEM768_DK_LEN 2400
#define MLKEM768_CT_LEN 1088

/* seed = d || z, 64 random bytes. dk has the expanded format of FIPS 203. */
void mlkem768_keypair(uint8_t ek[MLKEM768_EK_LEN], uint8_t dk[MLKEM768_DK_LEN], const uint8_t seed[64]);
void mlkem768_decaps(uint8_t ss[32], const uint8_t dk[MLKEM768_DK_LEN], const uint8_t ct[MLKEM768_CT_LEN]);

#endif /* PODKOP_MLKEM_H */
