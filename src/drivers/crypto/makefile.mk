src-$(CONFIG_DRIVERS_IMX_CAAM) += src/drivers/crypto/caam/imx_caam.c
src-$(CONFIG_DRIVERS_NXP_ELS) += src/drivers/crypto/nxp_els.c
src-$(CONFIG_DRIVERS_CRYPTO_MD5) += src/drivers/crypto/md5.c

include src/drivers/crypto/mbedtls/makefile.mk
