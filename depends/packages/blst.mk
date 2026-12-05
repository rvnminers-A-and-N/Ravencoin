package=blst
$(package)_version=0.3.17
$(package)_download_path=https://github.com/supranational/blst/archive/refs/tags
$(package)_download_file=v$($(package)_version).tar.gz
$(package)_file_name=$(package)-$($(package)_version).tar.gz
$(package)_sha256_hash=c3fef37b566b67419703b2bbb648e15176276af9a880c22aa8f5f2e8cecc2e4d

# BLS12-381 signatures for native masternodes (operator keys, ChainLocks).
# __BLST_PORTABLE__ picks the ADX code path at run time instead of from the build machine's CPU.
define $(package)_build_cmds
  CC="$($(package)_cc)" CFLAGS="$($(package)_cflags) $($(package)_cppflags) -O2 -fno-builtin -fPIC -Wall" AR="$($(package)_ar)" RANLIB="$($(package)_ranlib)" ./build.sh -D__BLST_PORTABLE__
endef

define $(package)_stage_cmds
  mkdir -p $($(package)_staging_prefix_dir)/include $($(package)_staging_prefix_dir)/lib && \
  cp bindings/blst.h bindings/blst_aux.h $($(package)_staging_prefix_dir)/include/ && \
  cp libblst.a $($(package)_staging_prefix_dir)/lib/
endef
