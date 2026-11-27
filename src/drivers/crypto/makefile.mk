src-$(CONFIG_DRIVERS_IMX_CAAM) += src/drivers/crypto/caam/imx_caam.c
src-$(CONFIG_DRIVERS_NXP_ELS) += src/drivers/crypto/nxp_els.c

include src/drivers/crypto/mbedtls/makefile.mk
