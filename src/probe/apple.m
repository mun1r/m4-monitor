/* Apple framework calls stay here. The sampler and renderer use C values. */
#import <Foundation/Foundation.h>
#import <CoreWLAN/CoreWLAN.h>
#import <CoreGraphics/CoreGraphics.h>
#import <SystemConfiguration/SystemConfiguration.h>
#import <IOKit/IOKitLib.h>
#import <IOKit/IOKitKeys.h>
#import <IOKit/ps/IOPowerSources.h>
#import <IOKit/ps/IOPSKeys.h>
#include <math.h>
#include <sys/sysctl.h>
#include "snapshot.h"
#include "sampler_internal.h"

int64_t probe_thermal_state(void) {
    @autoreleasepool { return [[NSProcessInfo processInfo] thermalState]; }
}

int64_t probe_low_power_mode(void) {
    if (@available(macOS 12.0, *)) {
        @autoreleasepool { return [[NSProcessInfo processInfo] isLowPowerModeEnabled]; }
    }
    return -1;
}

static const char *phy_name(CWPHYMode mode) {
    switch (mode) {
        case kCWPHYMode11a: return "802.11a";
        case kCWPHYMode11b: return "802.11b";
        case kCWPHYMode11g: return "802.11g";
        case kCWPHYMode11n: return "802.11n";
        case kCWPHYMode11ac: return "802.11ac";
        case kCWPHYMode11ax: return "802.11ax";
        default: return "";
    }
}

int64_t apple_wifi_read(const char *name, WifiRadio *radio) {
    *radio = (WifiRadio){0};
    if (!name || !name[0]) return -1;
    @autoreleasepool {
        NSString *bsd = [NSString stringWithUTF8String:name];
        if (!bsd) return -1;
        CWInterface *iface = [[CWWiFiClient sharedWiFiClient] interfaceWithName:bsd];
        if (!iface || !iface.powerOn) return -1;
        CWPHYMode phy = iface.activePHYMode;
        double rate = iface.transmitRate;
        if (phy == kCWPHYModeNone && !(rate > 0)) return -1;
        NSInteger signal = iface.rssiValue, noise = iface.noiseMeasurement;
        if (signal < 0 && signal >= -127) radio->rssi = (int)signal;
        if (noise < 0 && noise >= -127) radio->noise = (int)noise;
        radio->channel = (int)iface.wlanChannel.channelNumber;
        strlcpy(radio->phy, phy_name(phy), sizeof(radio->phy));
        return rate > 0 && rate <= 100000 ? (int64_t)(rate * 1e6 + 0.5) : -1;
    }
}

static void read_sysctl(const char *key, char *dest, size_t size) {
    size_t n = size;
    if (sysctlbyname(key, dest, &n, NULL, 0) != 0) dest[0] = 0;
    dest[size - 1] = 0;
}

void apple_system(Snapshot *s, SampleMask mask) {
    static char model[64], chip[96], os[32], source[32];
    static bool initialized;
    static int64_t rating = -1;
    static double last = -1000;
    if (!initialized) {
        read_sysctl("hw.model", model, sizeof(model));
        read_sysctl("machdep.cpu.brand_string", chip, sizeof(chip));
        read_sysctl("kern.osproductversion", os, sizeof(os));
        initialized = true;
    }
    probe_copy_ascii(s->model, sizeof(s->model), model);
    probe_copy_ascii(s->chip, sizeof(s->chip), chip);
    probe_copy_ascii(s->os, sizeof(s->os), os);
    if (!(mask & SAMPLE_THERMAL)) return;
    double now = probe_continuous_seconds();
    if (now - last >= POWER_SOURCE_MIN_SECONDS) {
        last = now;
        source[0] = 0;
        rating = -1;
        CFTypeRef info = IOPSCopyPowerSourcesInfo();
        if (info) {
            CFStringRef type = IOPSGetProvidingPowerSourceType(info);
            if (type && !CFStringGetCString(type, source, sizeof(source), kCFStringEncodingUTF8))
                source[0] = 0;
            CFRelease(info);
        }
        CFDictionaryRef adapter = IOPSCopyExternalPowerAdapterDetails();
        if (adapter) {
            CFTypeRef watts = CFDictionaryGetValue(adapter, CFSTR(kIOPSPowerAdapterWattsKey));
            if (!probe_cfnumber_i64(watts, &rating) || rating <= 0) rating = -1;
            CFRelease(adapter);
        }
    }
    probe_copy_ascii(s->power_source, sizeof(s->power_source), source);
    s->adapter_rating = rating;
}

/* Inventory can vary in size. Query it only for explicit one-shot reports. */
static NSArray *display_modes(void) {
    uint32_t count = 0;
    if (CGGetActiveDisplayList(0, NULL, &count) != kCGErrorSuccess || !count) return nil;
    NSMutableData *ids = [NSMutableData dataWithLength:count * sizeof(CGDirectDisplayID)];
    CGDirectDisplayID *list = ids.mutableBytes;
    if (!list || CGGetActiveDisplayList(count, list, &count) != kCGErrorSuccess) return nil;
    NSMutableArray *items = [NSMutableArray array];
    for (uint32_t i = 0; i < count; i++) {
        CGDisplayModeRef mode = CGDisplayCopyDisplayMode(list[i]);
        if (!mode) continue;
        double hz = CGDisplayModeGetRefreshRate(mode);
        [items addObject:@{@"id": @(list[i]), @"width_px": @(CGDisplayModeGetPixelWidth(mode)),
                           @"height_px": @(CGDisplayModeGetPixelHeight(mode)),
                           @"refresh_hz": (isfinite(hz) && hz > 0) ? @(hz) : [NSNull null]}];
        CGDisplayModeRelease(mode);
    }
    return items.count ? items : nil;
}

static NSArray *local_volumes(void) {
    NSArray *keys = @[NSURLVolumeIsLocalKey, NSURLVolumeTotalCapacityKey,
                      NSURLVolumeAvailableCapacityKey];
    NSArray *urls = [[NSFileManager defaultManager] mountedVolumeURLsIncludingResourceValuesForKeys:keys
                              options:NSVolumeEnumerationSkipHiddenVolumes];
    if (!urls) return nil;
    NSMutableArray *items = [NSMutableArray array];
    for (NSURL *url in urls) {
        if (![url.path hasPrefix:@"/Volumes/"]) continue;
        NSDictionary *attrs = [url resourceValuesForKeys:keys error:NULL];
        if (![attrs[NSURLVolumeIsLocalKey] isEqual:@YES]) continue;
        NSNumber *total = attrs[NSURLVolumeTotalCapacityKey];
        NSNumber *avail = attrs[NSURLVolumeAvailableCapacityKey];
        if (![total isKindOfClass:[NSNumber class]] || ![avail isKindOfClass:[NSNumber class]] ||
            total.longLongValue <= 0 || avail.longLongValue < 0) continue;
        [items addObject:@{@"mount":url.path, @"total_bytes":total, @"available_bytes":avail}];
    }
    return items;
}

static void network_settings(NSMutableDictionary *result) {
    SCDynamicStoreRef store = SCDynamicStoreCreate(NULL, CFSTR("m4-monitor"), NULL, NULL);
    if (!store) return;
    CFPropertyListRef dns = SCDynamicStoreCopyValue(store, CFSTR("State:/Network/Global/DNS"));
    CFPropertyListRef ip = SCDynamicStoreCopyValue(store, CFSTR("State:/Network/Global/IPv4"));
    if (dns) {
        if (CFGetTypeID(dns) == CFDictionaryGetTypeID()) {
            id servers = [(__bridge NSDictionary *)dns objectForKey:(__bridge NSString *)kSCPropNetDNSServerAddresses];
            if (servers) result[@"global_dns_servers"] = servers;
        }
        CFRelease(dns);
    }
    if (ip) {
        if (CFGetTypeID(ip) == CFDictionaryGetTypeID()) {
            id router = [(__bridge NSDictionary *)ip objectForKey:(__bridge NSString *)kSCPropNetIPv4Router];
            if (router) result[@"ipv4_router"] = router;
        }
        CFRelease(ip);
    }
    CFRelease(store);
}

char *apple_inventory(SampleMask mask, bool serial) {
    @autoreleasepool {
        NSMutableDictionary *result = [NSMutableDictionary dictionary];
        id displays = display_modes();
        if (displays) result[@"displays"] = displays;
        /* Counts fileglob objects. Duplicated descriptors may share an object. */
        int files = 0;
        size_t size = sizeof(files);
        if (sysctlbyname("kern.num_files", &files, &size, NULL, 0) == 0 &&
            size == sizeof(files) && files >= 0)
            result[@"open_file_objects"] = @(files);
        if (mask & SAMPLE_DISK) {
            id volumes = local_volumes();
            if (volumes) result[@"other_local_volumes"] = volumes;
        }
        if (mask & SAMPLE_NET) network_settings(result);
        if (serial) {
            io_service_t platform = IOServiceGetMatchingService(PROBE_IO_MAIN_PORT,
                                            IOServiceMatching("IOPlatformExpertDevice"));
            if (platform) {
                CFTypeRef value = IORegistryEntryCreateCFProperty(platform,
                                    CFSTR(kIOPlatformSerialNumberKey), kCFAllocatorDefault, 0);
                if (value) {
                    if (CFGetTypeID(value) == CFStringGetTypeID())
                        result[@"serial"] = (__bridge NSString *)value;
                    CFRelease(value);
                }
                IOObjectRelease(platform);
            }
        }
        if (![NSJSONSerialization isValidJSONObject:result]) return NULL;
        NSData *data = [NSJSONSerialization dataWithJSONObject:result options:NSJSONWritingSortedKeys error:NULL];
        return data ? strndup(data.bytes, data.length) : NULL;
    }
}
