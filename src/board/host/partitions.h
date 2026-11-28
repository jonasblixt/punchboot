#ifndef BOARD_HOST_PARTITIONS_H
#define BOARD_HOST_PARTITIONS_H

/* The host disk */
#define UUID_1eacedf3_3790_48c7_8ed8_9188ff49672b \
    (const unsigned char *)"\x1e\xac\xed\xf3\x37\x90\x48\xc7\x8e\xd8\x91\x88\xff\x49\x67\x2b"
#define PART_disk UUID_1eacedf3_3790_48c7_8ed8_9188ff49672b

#define UUID_2af755d8_8de5_45d5_a862_014cfa735ce0 \
    (const unsigned char *)"\x2a\xf7\x55\xd8\x8d\xe5\x45\xd5\xa8\x62\x01\x4c\xfa\x73\x5c\xe0"
#define PART_sys_a UUID_2af755d8_8de5_45d5_a862_014cfa735ce0

#define UUID_c046ccd8_0f2e_4036_984d_76c14dc73992 \
    (const unsigned char *)"\xc0\x46\xcc\xd8\x0f\x2e\x40\x36\x98\x4d\x76\xc1\x4d\xc7\x39\x92"
#define PART_sys_b UUID_c046ccd8_0f2e_4036_984d_76c14dc73992

#define UUID_c284387a_3377_4c0f_b5db_1bcbcff1ba1a \
    (const unsigned char *)"\xc2\x84\x38\x7a\x33\x77\x4c\x0f\xb5\xdb\x1b\xcb\xcf\xf1\xba\x1a"
#define UUID_ac6a1b62_7bd0_460b_9e6a_9a7831ccbfbb \
    (const unsigned char *)"\xac\x6a\x1b\x62\x7b\xd0\x46\x0b\x9e\x6a\x9a\x78\x31\xcc\xbf\xbb"

#define UUID_f5f8c9ae_efb5_4071_9ba9_d313b082281e \
    (const unsigned char *)"\xf5\xf8\xc9\xae\xef\xb5\x40\x71\x9b\xa9\xd3\x13\xb0\x82\x28\x1e"
#define PART_primary_state UUID_f5f8c9ae_efb5_4071_9ba9_d313b082281e

#define UUID_656ab3fc_5856_4a5e_a2ae_5a018313b3ee \
    (const unsigned char *)"\x65\x6a\xb3\xfc\x58\x56\x4a\x5e\xa2\xae\x5a\x01\x83\x13\xb3\xee"
#define PART_backup_state UUID_656ab3fc_5856_4a5e_a2ae_5a018313b3ee

#define UUID_44acdcbe_dcb0_4d89_b0ad_8f96967f8c95 \
    (const unsigned char *)"\x44\xac\xdc\xbe\xdc\xb0\x4d\x89\xb0\xad\x8f\x96\x96\x7f\x8c\x95"
#define PART_fusebox UUID_44acdcbe_dcb0_4d89_b0ad_8f96967f8c95

#define UUID_ff4ddc6c_ad7a_47e8_8773_6729392dd1b5 \
    (const unsigned char *)"\xff\x4d\xdc\x6c\xad\x7a\x47\xe8\x87\x73\x67\x29\x39\x2d\xd1\xb5"
#define PART_readable UUID_ff4ddc6c_ad7a_47e8_8773_6729392dd1b5

/* The memory mapped flash (--nor) and its static table */
#define UUID_c1d0d298_8b7c_4a27_82a5_0f40a79b7142 \
    (const unsigned char *)"\xc1\xd0\xd2\x98\x8b\x7c\x4a\x27\x82\xa5\x0f\x40\xa7\x9b\x71\x42"
#define PART_nor UUID_c1d0d298_8b7c_4a27_82a5_0f40a79b7142

#define UUID_f65e995f_d1f0_48cb_b1ff_44fa21c4f234 \
    (const unsigned char *)"\xf6\x5e\x99\x5f\xd1\xf0\x48\xcb\xb1\xff\x44\xfa\x21\xc4\xf2\x34"
#define PART_nor_in_place UUID_f65e995f_d1f0_48cb_b1ff_44fa21c4f234

#define UUID_105ef3a6_cf80_445c_be8b_29089499c09e \
    (const unsigned char *)"\x10\x5e\xf3\xa6\xcf\x80\x44\x5c\xbe\x8b\x29\x08\x94\x99\xc0\x9e"
#define PART_nor_loaded UUID_105ef3a6_cf80_445c_be8b_29089499c09e

#define UUID_5e808588_1c7a_4755_8729_5f4256610cdb \
    (const unsigned char *)"\x5e\x80\x85\x88\x1c\x7a\x47\x55\x87\x29\x5f\x42\x56\x61\x0c\xdb"
#define PART_nor_not_bootable UUID_5e808588_1c7a_4755_8729_5f4256610cdb

/* pb's two copies and the trial update's record partition in the flash
 * (--pb-copies, boot.md 2.1) */
#define UUID_67ef8a26_152d_42a2_983d_af265145ec0e \
    (const unsigned char *)"\x67\xef\x8a\x26\x15\x2d\x42\xa2\x98\x3d\xaf\x26\x51\x45\xec\x0e"
#define PART_pb_copy UUID_67ef8a26_152d_42a2_983d_af265145ec0e

#define UUID_2e1f4d09_c8ad_47bb_8317_69a39285fb9e \
    (const unsigned char *)"\x2e\x1f\x4d\x09\xc8\xad\x47\xbb\x83\x17\x69\xa3\x92\x85\xfb\x9e"
#define PART_pb_other UUID_2e1f4d09_c8ad_47bb_8317_69a39285fb9e

#define UUID_cb04d0b3_e36e_4267_98e2_c613c20f886e \
    (const unsigned char *)"\xcb\x04\xd0\xb3\xe3\x6e\x42\x67\x98\xe2\xc6\x13\xc2\x0f\x88\x6e"
#define PART_pb_record UUID_cb04d0b3_e36e_4267_98e2_c613c20f886e
#endif
