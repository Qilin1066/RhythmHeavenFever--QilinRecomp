package io.github.qilin1066.beatthebeat;

// What the start screen says about a device's Vulkan version (VulkanSupport), on a desktop JVM.
public final class VulkanSupportTest {
    private static int checks;

    private static void check(boolean condition, String what) {
        ++checks;
        if (!condition) throw new AssertionError(what);
    }

    public static void main(String[] args) {
        check(!VulkanSupport.enough(0), "no Vulkan is not enough");
        check(!VulkanSupport.enough(0x00401000), "1.1 is not enough");
        check(!VulkanSupport.enough(0x00402FFF), "1.2 is not enough");
        check(VulkanSupport.enough(0x00403000), "1.3.0 is");
        check(VulkanSupport.enough(0x00404000), "1.4 is");
        check(VulkanSupport.status(0).equals("This device has no Vulkan. The game needs Vulkan 1.3."), "none declared");
        check(VulkanSupport.status(0x00401000).equals("This device has Vulkan 1.1. The game needs Vulkan 1.3."), "1.1 declared");
        System.out.println("VulkanSupport: " + checks + " checks passed");
    }
}
