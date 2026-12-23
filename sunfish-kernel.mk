# SUNFISH_KERNEL selects the kernel (source, config, dtb/dtbo images).
# 4.19 = kernel/google/msm-4.19 (vendor/sunfish.config, shared with crosshatch
# and coral), 4.14 = kernel/google/msm-4.14 (sunfish_defconfig).
# The product side needs no switch: the power config and sepolicy carry both
# kernels' sysfs names. Public releases need 4.14 on lineage-24.0_pr_pub.
SUNFISH_KERNEL ?= 4.19
