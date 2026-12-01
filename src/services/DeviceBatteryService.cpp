#include "services/DeviceBatteryService.hpp"
#include "core/JsonLite.hpp"
#include "core/StringUtil.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cfgmgr32.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <unordered_map>
#include <unordered_set>

namespace pn {

namespace {

constexpr DEVPROPKEY kDevPkeyDeviceDesc = {
    { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 2
};
constexpr DEVPROPKEY kDevPkeyFriendlyName = {
    { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14
};
constexpr DEVPROPKEY kDevPkeyContainerId = {
    { 0x8c7ed206, 0x3f8a, 0x4827, { 0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c } }, 2
};
constexpr DEVPROPKEY kDevPkeyContainerCategory = {
    { 0x78c34fc8, 0x104a, 0x4aca, { 0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57 } }, 90
};
constexpr DEVPROPKEY kDevPkeyIsConnected = {
    { 0x83da6326, 0x97a6, 0x4088, { 0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29 } }, 15
};
constexpr DEVPROPKEY kDevPkeyBtBattery = {
    { 0x104ea319, 0x6ee2, 0x4701, { 0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5 } }, 2
};
constexpr DEVPROPKEY kDevPkeyBtAddress = {
    { 0x2bd67d8b, 0x8beb, 0x48d5, { 0x87, 0xe0, 0x6c, 0xda, 0x34, 0x28, 0x04, 0x0a } }, 1
};
constexpr DEVPROPKEY kDevPkeyBtCodLegacy = {
    { 0x2bd67d8b, 0x8beb, 0x48d5, { 0x87, 0xe0, 0x6c, 0xda, 0x34, 0x28, 0x04, 0x0a } }, 4
};
constexpr DEVPROPKEY kDevPkeyBtCodPrimary = {
    { 0x2bd67d8b, 0x8beb, 0x48d5, { 0x87, 0xe0, 0x6c, 0xda, 0x34, 0x28, 0x04, 0x0a } }, 10
};

#pragma pack(push, 1)
struct XInputBatteryInfoNative {
    BYTE BatteryType;
    BYTE BatteryLevel;
};
#pragma pack(pop)
using XInputGetBatteryInformationFn = DWORD(WINAPI*)(DWORD dwUserIndex, BYTE devType, XInputBatteryInfoNative* pBatteryInformation);

bool ContainsAny(const std::string& hayLower, std::initializer_list<const char*> needles) {
    for (const char* n : needles) {
        if (hayLower.find(n) != std::string::npos) return true;
    }
    return false;
}

bool IsEarbudsName(const std::string& low) {
    return ContainsAny(low, {
        "buds", "airpods", "enco", "earbud", "tws", "freebuds",
        "wf-", "earfun", "t01", "in-ear", "earpods"
    });
}

DeviceCategory InferDeviceCategory(const std::string& name, DeviceCategory fallback = DeviceCategory::Other) {
    std::string low = ToLowerAscii(name);
    if (IsEarbudsName(low)) {
        return DeviceCategory::Earbuds;
    }
    if (ContainsAny(low, {"soundbar", "speaker", "boombox", "subwoofer", "homepod", "sonos", "leviathan"})) {
        return DeviceCategory::Speaker;
    }
    if (ContainsAny(low, {"keyboard", "kbd", "keychron", "m84", "nuphy", "lofree", "huntsman"})) {
        return DeviceCategory::Keyboard;
    }
    if (ContainsAny(low, {"mouse", "aj159", "aj199", "superlight", "g pro", "viper", "deathadder", "basilisk", "orochi", "mx master", "mx anywhere", "g304", "g305", "vxe", "lamzu", "pulsar", "beast", "8k"})) {
        return DeviceCategory::Mouse;
    }
    if (ContainsAny(low, {"headset", "headphone", "gaea", "wh-", "cloud", "arctis", "kraken", "barracuda", "blackshark", "g733", "g435", "hyperx"})) {
        return DeviceCategory::Headset;
    }
    if (ContainsAny(low, {"controller", "xbox", "dualsense", "dualshock", "gamepad", "8bitdo"})) {
        return DeviceCategory::Gamepad;
    }
    if (ContainsAny(low, {"jbl", "marshall", "bose", "srs-", "edifier", "harman", "kardon", "xtreme"})) {
        return DeviceCategory::Speaker;
    }
    return fallback;
}

DeviceCategory CategoryFromOsMetadata(const std::vector<std::string>& containerCats,
                                      ULONG btCod,
                                      const std::string& nameLower) {
    bool hasKbd = false;
    bool hasMouse = false;
    bool hasGamepad = false;
    bool hasSpeaker = false;
    bool hasHeadphone = false;
    for (const auto& cat : containerCats) {
        std::string c = ToLowerAscii(cat);
        if (c.find("input.keyboard") != std::string::npos) hasKbd = true;
        else if (c.find("input.mouse") != std::string::npos ||
                 c.find("input.trackball") != std::string::npos ||
                 c.find("input.touchpad") != std::string::npos) hasMouse = true;
        else if (c.find("gaming.") != std::string::npos) hasGamepad = true;
        else if (c.find("audio.speaker") != std::string::npos ||
                 c.find("audio.soundbar") != std::string::npos) hasSpeaker = true;
        else if (c.find("audio.headphone") != std::string::npos ||
                 c.find("audio.headset") != std::string::npos) hasHeadphone = true;
    }
    if (hasGamepad) return DeviceCategory::Gamepad;
    if (hasKbd && hasMouse) {
        return (nameLower.find("mouse") != std::string::npos) ? DeviceCategory::Mouse : DeviceCategory::Keyboard;
    }
    if (hasKbd) return DeviceCategory::Keyboard;
    if (hasMouse) return DeviceCategory::Mouse;
    if (hasSpeaker) {
        if (IsEarbudsName(nameLower)) return DeviceCategory::Earbuds;
        if (ContainsAny(nameLower, {"headset", "headphone"})) return DeviceCategory::Headset;
        return DeviceCategory::Speaker;
    }
    if (hasHeadphone) {
        if (ContainsAny(nameLower, {"soundbar", "speaker"})) return DeviceCategory::Speaker;
        return IsEarbudsName(nameLower) ? DeviceCategory::Earbuds : DeviceCategory::Headset;
    }

    if (btCod != 0) {
        ULONG major = (btCod >> 8) & 0x1FUL;
        if (major == 0x05) { // Peripheral
            ULONG sub4 = (btCod >> 2) & 0x0FUL;
            ULONG top2 = (btCod >> 6) & 0x03UL;
            if (sub4 == 1 || sub4 == 2) return DeviceCategory::Gamepad;
            if (top2 == 1) return DeviceCategory::Keyboard;
            if (top2 == 2) return DeviceCategory::Mouse;
            if (top2 == 3) {
                return (nameLower.find("mouse") != std::string::npos) ? DeviceCategory::Mouse : DeviceCategory::Keyboard;
            }
        } else if (major == 0x04) { // Audio/Video
            ULONG avMinor = (btCod >> 2) & 0x3FUL;
            if (avMinor == 5 || avMinor == 7 || avMinor == 8 || avMinor == 10) {
                if (IsEarbudsName(nameLower)) return DeviceCategory::Earbuds;
                if (ContainsAny(nameLower, {"headset", "headphone"})) return DeviceCategory::Headset;
                return DeviceCategory::Speaker;
            }
            if (avMinor == 1 || avMinor == 2 || avMinor == 6) {
                if (ContainsAny(nameLower, {"soundbar", "speaker"})) return DeviceCategory::Speaker;
                return IsEarbudsName(nameLower) ? DeviceCategory::Earbuds : DeviceCategory::Headset;
            }
        }
    }
    return DeviceCategory::Other;
}

DeviceCategory ResolveDeviceCategory(const std::string& name,
                                     const std::vector<std::string>& osCats,
                                     ULONG btCod,
                                     DeviceCategory hidHint,
                                     DeviceCategory fallback) {
    std::string low = ToLowerAscii(name);
    DeviceCategory osCat = CategoryFromOsMetadata(osCats, btCod, low);
    if (osCat != DeviceCategory::Other) {
        if (osCat == DeviceCategory::Headset && IsEarbudsName(low)) return DeviceCategory::Earbuds;
        return osCat;
    }
    if (hidHint != DeviceCategory::Other) return hidHint;
    return InferDeviceCategory(name, fallback);
}

std::string CleanBluetoothDeviceName(std::string name) {
    name = TrimAscii(name);
    static const char* kSuffixes[] = {
        " Hands-Free AG Audio",
        " Hands-Free AG",
        " Hands-Free",
        " Avrcp Transport",
        " A2DP SNK",
        " Stereo",
        " Audio",
        " LE"
    };
    for (const char* suf : kSuffixes) {
        size_t slen = std::strlen(suf);
        if (name.size() > slen + 2 &&
            _stricmp(name.c_str() + name.size() - slen, suf) == 0) {
            name.resize(name.size() - slen);
            name = TrimAscii(name);
        }
    }
    return name;
}

bool ReadDevNodeStringProp(DEVINST devInst, const DEVPROPKEY& key, std::string& out) {
    DEVPROPTYPE type = 0;
    ULONG bufSize = 0;
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devInst, &key, &type, nullptr, &bufSize, 0);
    if (cr != CR_BUFFER_SMALL || bufSize < sizeof(wchar_t)) return false;
    std::vector<BYTE> buf(bufSize, 0);
    cr = CM_Get_DevNode_PropertyW(devInst, &key, &type, buf.data(), &bufSize, 0);
    if (cr != CR_SUCCESS || type != DEVPROP_TYPE_STRING) return false;
    const wchar_t* ws = reinterpret_cast<const wchar_t*>(buf.data());
    out = TrimAscii(WideToUtf8(ws));
    return !out.empty();
}

bool ReadDevNodeStringListProp(DEVINST devInst, const DEVPROPKEY& key, std::vector<std::string>& out) {
    DEVPROPTYPE type = 0;
    ULONG bufSize = 0;
    CONFIGRET cr = CM_Get_DevNode_PropertyW(devInst, &key, &type, nullptr, &bufSize, 0);
    if (cr != CR_BUFFER_SMALL || bufSize < sizeof(wchar_t)) return false;
    std::vector<BYTE> buf(bufSize, 0);
    cr = CM_Get_DevNode_PropertyW(devInst, &key, &type, buf.data(), &bufSize, 0);
    if (cr != CR_SUCCESS || (type != DEVPROP_TYPE_STRING && type != DEVPROP_TYPE_STRING_LIST)) return false;
    const wchar_t* ws = reinterpret_cast<const wchar_t*>(buf.data());
    size_t maxChars = bufSize / sizeof(wchar_t);
    size_t pos = 0;
    while (pos < maxChars && ws[pos] != L'\0') {
        size_t len = 0;
        while (pos + len < maxChars && ws[pos + len] != L'\0') ++len;
        std::string item = TrimAscii(WideToUtf8(std::wstring(ws + pos, len)));
        if (!item.empty()) out.push_back(std::move(item));
        pos += len + 1;
        if (type == DEVPROP_TYPE_STRING) break;
    }
    return !out.empty();
}

void ReadContainerCategoriesWithAncestors(DEVINST devInst, std::vector<std::string>& out) {
    DEVINST cur = devInst;
    for (int depth = 0; depth < 3 && cur != 0; ++depth) {
        if (ReadDevNodeStringListProp(cur, kDevPkeyContainerCategory, out)) break;
        DEVINST parent = 0;
        if (CM_Get_Parent(&parent, cur, 0) != CR_SUCCESS || parent == 0) break;
        cur = parent;
    }
}

bool ReadDevNodeGuidString(DEVINST devInst, const DEVPROPKEY& key, std::string& out) {
    DEVPROPTYPE type = 0;
    GUID g{};
    ULONG bufSize = sizeof(g);
    if (CM_Get_DevNode_PropertyW(devInst, &key, &type, reinterpret_cast<PBYTE>(&g), &bufSize, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_GUID) {
        return false;
    }
    GUID zero{};
    if (std::memcmp(&g, &zero, sizeof(GUID)) == 0) return false;
    char str[48]{};
    std::snprintf(str, sizeof(str), "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                  g.Data1, g.Data2, g.Data3,
                  g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
                  g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    out = str;
    return true;
}

bool ReadDevNodeUint32Prop(DEVINST devInst, const DEVPROPKEY& key, ULONG& out) {
    DEVPROPTYPE type = 0;
    ULONG val = 0;
    ULONG bufSize = sizeof(val);
    if (CM_Get_DevNode_PropertyW(devInst, &key, &type, reinterpret_cast<PBYTE>(&val), &bufSize, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_UINT32) {
        return false;
    }
    out = val;
    return true;
}

bool ReadDevNodeBatteryProp(DEVINST devInst, const DEVPROPKEY& key, int& out) {
    DEVPROPTYPE type = 0;
    BYTE buf[16]{};
    ULONG bufSize = sizeof(buf);
    if (CM_Get_DevNode_PropertyW(devInst, &key, &type, buf, &bufSize, 0) != CR_SUCCESS) {
        return false;
    }
    if (type == DEVPROP_TYPE_BYTE && bufSize >= 1 && buf[0] <= 100) {
        out = static_cast<int>(buf[0]);
        return true;
    }
    if (type == DEVPROP_TYPE_UINT32 && bufSize >= sizeof(ULONG)) {
        ULONG val = 0;
        std::memcpy(&val, buf, sizeof(ULONG));
        if (val <= 100) {
            out = static_cast<int>(val);
            return true;
        }
    }
    return false;
}

bool ReadDevNodeBoolProp(DEVINST devInst, const DEVPROPKEY& key, bool& out) {
    DEVPROPTYPE type = 0;
    DEVPROP_BOOLEAN val = 0;
    ULONG bufSize = sizeof(val);
    if (CM_Get_DevNode_PropertyW(devInst, &key, &type, reinterpret_cast<PBYTE>(&val), &bufSize, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_BOOLEAN) {
        return false;
    }
    out = (val != 0);
    return true;
}

std::string ExtractHexMacFromText(const std::string& text) {
    std::string upper;
    upper.reserve(text.size());
    for (char c : text) {
        upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    auto find12HexAfter = [&](const char* marker) -> std::string {
        size_t pos = upper.find(marker);
        if (pos == std::string::npos) return "";
        pos += std::strlen(marker);
        std::string hex;
        for (size_t i = pos; i < upper.size() && hex.size() < 12; ++i) {
            if (std::isxdigit(static_cast<unsigned char>(upper[i]))) {
                hex.push_back(upper[i]);
            } else if (upper[i] == ':' || upper[i] == '-') {
                continue;
            } else {
                break;
            }
        }
        return hex.size() == 12 ? hex : "";
    };

    std::string mac = find12HexAfter("DEV_");
    if (!mac.empty()) return mac;
    mac = find12HexAfter("BLUETOOTHDEVICE_");
    if (!mac.empty()) return mac;

    // Last fallback: standalone 12 hex digits right before '_' or end
    size_t run = 0;
    for (size_t i = 0; i <= upper.size(); ++i) {
        bool isHex = (i < upper.size()) && std::isxdigit(static_cast<unsigned char>(upper[i]));
        if (isHex) {
            ++run;
        } else {
            if (run == 12) {
                std::string cand = upper.substr(i - 12, 12);
                if (cand != "000000000000") return cand;
            }
            run = 0;
        }
    }
    return "";
}

uint64_t ParseHexMacU64(const std::string& hex12) {
    if (hex12.size() != 12) return 0;
    try {
        return std::stoull(hex12, nullptr, 16);
    } catch (...) {
        return 0;
    }
}

int QueryWinrtBleBattery(uint64_t btAddr) {
    if (btAddr == 0) return -1;
    try {
        using namespace winrt::Windows::Devices::Bluetooth;
        using namespace winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
        using namespace winrt::Windows::Foundation;
        using namespace winrt::Windows::Storage::Streams;

        auto devOp = BluetoothLEDevice::FromBluetoothAddressAsync(btAddr);
        if (devOp.wait_for(std::chrono::milliseconds(1100)) != AsyncStatus::Completed) return -1;
        BluetoothLEDevice dev = devOp.GetResults();
        if (!dev || dev.ConnectionStatus() != BluetoothConnectionStatus::Connected) {
            if (dev) dev.Close();
            return -1;
        }

        auto tryReadBattery = [&](BluetoothCacheMode mode) -> int {
            int minPct = -1;
            auto svcOp = dev.GetGattServicesForUuidAsync(GattServiceUuids::Battery(), mode);
            if (svcOp.wait_for(std::chrono::milliseconds(1100)) == AsyncStatus::Completed) {
                auto svcRes = svcOp.GetResults();
                if (svcRes && svcRes.Status() == GattCommunicationStatus::Success) {
                    for (uint32_t i = 0; i < svcRes.Services().Size(); ++i) {
                        auto svc = svcRes.Services().GetAt(i);
                        auto chrOp = svc.GetCharacteristicsForUuidAsync(GattCharacteristicUuids::BatteryLevel(), mode);
                        if (chrOp.wait_for(std::chrono::milliseconds(1000)) == AsyncStatus::Completed) {
                            auto chrRes = chrOp.GetResults();
                            if (chrRes && chrRes.Status() == GattCommunicationStatus::Success) {
                                for (uint32_t j = 0; j < chrRes.Characteristics().Size(); ++j) {
                                    auto chr = chrRes.Characteristics().GetAt(j);
                                    auto valOp = chr.ReadValueAsync(mode);
                                    if (valOp.wait_for(std::chrono::milliseconds(1000)) == AsyncStatus::Completed) {
                                        auto valRes = valOp.GetResults();
                                        if (valRes && valRes.Status() == GattCommunicationStatus::Success &&
                                            valRes.Value() && valRes.Value().Length() >= 1) {
                                            DataReader reader = DataReader::FromBuffer(valRes.Value());
                                            BYTE b = reader.ReadByte();
                                            if (b <= 100) {
                                                int val = static_cast<int>(b);
                                                minPct = (minPct < 0) ? val : std::min(minPct, val);
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        svc.Close();
                    }
                }
            }
            return minPct;
        };

        int pct = tryReadBattery(BluetoothCacheMode::Cached);
        if (pct < 0) {
            pct = tryReadBattery(BluetoothCacheMode::Uncached);
        }
        dev.Close();
        return pct;
    } catch (...) {
        return -1;
    }
}

bool IsGenericBluetoothServiceName(const std::string& name) {
    if (name.empty()) return true;
    static const char* kGeneric[] = {
        "Bluetooth Device",
        "Bluetooth Peripheral Device",
        "Bluetooth HID Device",
        "Device Identification Service",
        "Service Discovery Service",
        "Bluetooth LE Generic Attribute Service",
        "Bluetooth LE Generic Access Service",
        "Battery Service",
        "Microsoft Bluetooth Hands-Free Profile AudioGateway role",
        "Microsoft Bluetooth A2dp Source",
        "Microsoft Bluetooth Avrcp Transport Driver",
        "Headset",
        "Audio Sink",
        "Generic Attribute Profile"
    };
    for (const char* g : kGeneric) {
        if (_stricmp(name.c_str(), g) == 0) return true;
    }
    return false;
}

void AppendUniqueCategories(std::vector<std::string>& dst, const std::vector<std::string>& src) {
    for (const auto& s : src) {
        if (std::find(dst.begin(), dst.end(), s) == dst.end()) {
            dst.push_back(s);
        }
    }
}

void ScanBluetoothDevices(std::vector<DeviceBatteryInfo>& out,
                          std::unordered_map<std::string, size_t>& btIndexByContainerId) {
    struct BtGroup {
        std::string key;
        std::string macHex;
        std::string containerId;
        std::string name;
        int battery = -1;
        bool isBle = false;
        bool hasConnectedFlag = false;
        bool anyConnected = false;
        ULONG classOfDevice = 0;
        std::vector<std::string> osCategories;
    };
    std::unordered_map<std::string, BtGroup> groups;
    std::unordered_map<std::string, std::string> macToKey;
    std::unordered_map<std::string, std::string> cidToKey;

    auto mergeGroup = [&](BtGroup& dst, const BtGroup& src) {
        if (dst.macHex.empty() && !src.macHex.empty()) dst.macHex = src.macHex;
        if (dst.containerId.empty() && !src.containerId.empty()) dst.containerId = src.containerId;
        dst.isBle = dst.isBle || src.isBle;
        if (src.hasConnectedFlag) {
            dst.hasConnectedFlag = true;
            if (src.anyConnected) dst.anyConnected = true;
        }
        if (!src.name.empty() && (dst.name.empty() || src.name.size() < dst.name.size())) {
            dst.name = src.name;
        }
        if (src.battery >= 0 && dst.battery < 0) {
            dst.battery = src.battery;
        }
        if (dst.classOfDevice == 0 && src.classOfDevice != 0) {
            dst.classOfDevice = src.classOfDevice;
        }
        AppendUniqueCategories(dst.osCategories, src.osCategories);
    };

    struct BtEnumSpec {
        const wchar_t* enumerator;
        bool isBle;
    };
    static const BtEnumSpec kEnums[] = {
        { L"BTHENUM", false },
        { L"BTHLE", true },
        { L"BTHLEDEVICE", true }
    };

    std::vector<wchar_t> idList;
    for (const auto& spec : kEnums) {
        ULONG listChars = 0;
        ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
        if (CM_Get_Device_ID_List_SizeW(&listChars, spec.enumerator, flags) != CR_SUCCESS || listChars < 2) {
            continue;
        }
        idList.assign(listChars + 2, L'\0');
        if (CM_Get_Device_ID_ListW(spec.enumerator, idList.data(), listChars, flags) != CR_SUCCESS) {
            continue;
        }

        for (const wchar_t* p = idList.data(); *p != L'\0'; p += std::wcslen(p) + 1) {
            DEVINST devInst = 0;
            if (CM_Locate_DevNodeW(&devInst, const_cast<DEVINSTID_W>(p), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) {
                continue;
            }

            std::string instUtf8 = WideToUtf8(p);
            std::string macHex;
            std::string addrProp;
            if (ReadDevNodeStringProp(devInst, kDevPkeyBtAddress, addrProp)) {
                macHex = ExtractHexMacFromText("DEV_" + addrProp);
            }
            if (macHex.empty()) {
                macHex = ExtractHexMacFromText(instUtf8);
            }

            std::string containerId;
            ReadDevNodeGuidString(devInst, kDevPkeyContainerId, containerId);

            std::string kMac = !macHex.empty() && macToKey.count(macHex) ? macToKey[macHex] : "";
            std::string kCid = !containerId.empty() && cidToKey.count(containerId) ? cidToKey[containerId] : "";

            std::string groupKey;
            if (!kMac.empty() && !kCid.empty() && kMac != kCid) {
                mergeGroup(groups[kMac], groups[kCid]);
                groups.erase(kCid);
                for (auto& kv : macToKey) {
                    if (kv.second == kCid) kv.second = kMac;
                }
                for (auto& kv : cidToKey) {
                    if (kv.second == kCid) kv.second = kMac;
                }
                groupKey = kMac;
            } else if (!kMac.empty()) {
                groupKey = kMac;
            } else if (!kCid.empty()) {
                groupKey = kCid;
            } else {
                groupKey = !macHex.empty() ? ("mac:" + macHex) : (!containerId.empty() ? ("cid:" + containerId) : ("id:" + instUtf8));
            }

            if (!macHex.empty()) macToKey[macHex] = groupKey;
            if (!containerId.empty()) cidToKey[containerId] = groupKey;

            std::string friendly;
            if (!ReadDevNodeStringProp(devInst, kDevPkeyFriendlyName, friendly)) {
                ReadDevNodeStringProp(devInst, kDevPkeyDeviceDesc, friendly);
            }
            friendly = CleanBluetoothDeviceName(std::move(friendly));

            bool connProp = true;
            bool hasConnProp = ReadDevNodeBoolProp(devInst, kDevPkeyIsConnected, connProp);

            int battVal = -1;
            bool hasBatt = ReadDevNodeBatteryProp(devInst, kDevPkeyBtBattery, battVal);

            ULONG codVal = 0;
            if (!ReadDevNodeUint32Prop(devInst, kDevPkeyBtCodPrimary, codVal)) {
                ReadDevNodeUint32Prop(devInst, kDevPkeyBtCodLegacy, codVal);
            }

            std::vector<std::string> osCats;
            ReadContainerCategoriesWithAncestors(devInst, osCats);

            auto& grp = groups[groupKey];
            grp.key = groupKey;
            if (grp.macHex.empty() && !macHex.empty()) grp.macHex = macHex;
            if (grp.containerId.empty() && !containerId.empty()) grp.containerId = containerId;
            grp.isBle = grp.isBle || spec.isBle;
            if (hasConnProp) {
                grp.hasConnectedFlag = true;
                if (connProp) grp.anyConnected = true;
            }
            if (!IsGenericBluetoothServiceName(friendly)) {
                if (grp.name.empty() || friendly.size() < grp.name.size()) {
                    grp.name = friendly;
                }
            }
            if (hasBatt) {
                grp.battery = battVal;
            }
            if (grp.classOfDevice == 0 && codVal != 0) {
                grp.classOfDevice = codVal;
            }
            AppendUniqueCategories(grp.osCategories, osCats);
        }
    }

    for (auto& [k, grp] : groups) {
        if (grp.hasConnectedFlag && !grp.anyConnected) continue;
        if (grp.name.empty()) continue;

        if (grp.battery < 0 && grp.isBle && !grp.macHex.empty()) {
            uint64_t addr = ParseHexMacU64(grp.macHex);
            int gattPct = QueryWinrtBleBattery(addr);
            if (gattPct >= 0) {
                grp.battery = gattPct;
            }
        }

        DeviceBatteryInfo info;
        info.id = "bt:" + (grp.macHex.empty() ? grp.key : grp.macHex);
        info.name = grp.name;
        info.category = ResolveDeviceCategory(grp.name, grp.osCategories, grp.classOfDevice,
                                              DeviceCategory::Other, DeviceCategory::Other);
        info.transport = DeviceTransport::Bluetooth;
        info.batteryPercent = grp.battery;
        info.isCharging = false;
        info.isConnected = true;
        info.statusDetail = (grp.battery >= 0) ? "Bluetooth" : "Terhubung (Bluetooth)";
        out.push_back(std::move(info));
        if (!grp.containerId.empty()) {
            btIndexByContainerId[grp.containerId] = out.size() - 1;
        }
    }
}

bool IsLikelyWirelessAudioHid(const std::string& prodName) {
    std::string low = ToLowerAscii(prodName);
    return ContainsAny(low, {
        "gaea", "daxa", "rexus", "headset", "headphone", "earphone",
        "hyperx", "steelseries", "arctis", "logitech", "razer", "corsair",
        "fantech", "noir", "wireless audio", "barracuda", "blackshark",
        "soundbar", "wireless speaker"
    });
}

struct StdHidBatterySpec {
    HIDP_REPORT_TYPE reportType = HidP_Feature;
    USHORT usagePage = 0;
    USHORT usage = 0;
    USHORT linkCollection = 0;
    BYTE reportId = 0;
    LONG logicalMin = 0;
    LONG logicalMax = 100;
    bool hasCharging = false;
    bool chargingIsButton = false;
    USHORT chargingUsagePage = 0;
    USHORT chargingUsage = 0;
    USHORT chargingLinkCollection = 0;
};

void ExtractStdHidBatterySpecsForType(PHIDP_PREPARSED_DATA ppd,
                                      HIDP_REPORT_TYPE rtype,
                                      USHORT valCapCount,
                                      USHORT btnCapCount,
                                      std::vector<StdHidBatterySpec>& outSpecs) {
    if (valCapCount == 0) return;
    USHORT vcCount = valCapCount;
    std::vector<HIDP_VALUE_CAPS> vcaps(vcCount);
    if (HidP_GetValueCaps(rtype, vcaps.data(), &vcCount, ppd) != HIDP_STATUS_SUCCESS) {
        return;
    }

    auto matchBatteryUsage = [](const HIDP_VALUE_CAPS& vc, USHORT& matchedUsage) -> bool {
        auto hasUsage = [&](USHORT target) {
            return vc.IsRange
                ? (target >= vc.Range.UsageMin && target <= vc.Range.UsageMax)
                : (vc.NotRange.Usage == target);
        };
        if (vc.UsagePage == 0x0006 && hasUsage(0x0020)) {
            matchedUsage = 0x0020;
            return true;
        }
        if (vc.UsagePage == 0x0084 || vc.UsagePage == 0x0085) {
            for (USHORT u : { USHORT(0x0064), USHORT(0x0065), USHORT(0x0066) }) {
                if (hasUsage(u)) {
                    matchedUsage = u;
                    return true;
                }
            }
        }
        return false;
    };

    std::vector<HIDP_BUTTON_CAPS> bcaps;
    USHORT bcCount = btnCapCount;
    if (bcCount > 0) {
        bcaps.resize(bcCount);
        if (HidP_GetButtonCaps(rtype, bcaps.data(), &bcCount, ppd) != HIDP_STATUS_SUCCESS) {
            bcaps.clear();
            bcCount = 0;
        }
    }

    for (USHORT v = 0; v < vcCount; ++v) {
        const auto& vc = vcaps[v];
        USHORT matchedU = 0;
        if (!matchBatteryUsage(vc, matchedU)) continue;

        bool dup = false;
        for (const auto& existing : outSpecs) {
            if (existing.reportType == rtype && existing.reportId == vc.ReportID) {
                dup = true;
                break;
            }
        }
        if (dup) continue;

        StdHidBatterySpec spec;
        spec.reportType = rtype;
        spec.usagePage = vc.UsagePage;
        spec.usage = matchedU;
        spec.linkCollection = vc.LinkCollection;
        spec.reportId = vc.ReportID;
        spec.logicalMin = vc.LogicalMin;
        spec.logicalMax = vc.LogicalMax;

        // Check same report for standard Power/Battery charging or AC-present flags
        for (USHORT cv = 0; cv < vcCount && !spec.hasCharging; ++cv) {
            const auto& cvc = vcaps[cv];
            if (cvc.ReportID != vc.ReportID) continue;
            if (cvc.UsagePage != 0x0084 && cvc.UsagePage != 0x0085) continue;
            for (USHORT cu : { USHORT(0x0044), USHORT(0x00D0) }) {
                bool match = cvc.IsRange
                    ? (cu >= cvc.Range.UsageMin && cu <= cvc.Range.UsageMax)
                    : (cvc.NotRange.Usage == cu);
                if (match) {
                    spec.hasCharging = true;
                    spec.chargingIsButton = false;
                    spec.chargingUsagePage = cvc.UsagePage;
                    spec.chargingUsage = cu;
                    spec.chargingLinkCollection = cvc.LinkCollection;
                    break;
                }
            }
        }
        for (USHORT cb = 0; cb < bcCount && !spec.hasCharging; ++cb) {
            const auto& cbc = bcaps[cb];
            if (cbc.ReportID != vc.ReportID) continue;
            if (cbc.UsagePage != 0x0084 && cbc.UsagePage != 0x0085) continue;
            for (USHORT cu : { USHORT(0x0044), USHORT(0x00D0) }) {
                bool match = cbc.IsRange
                    ? (cu >= cbc.Range.UsageMin && cu <= cbc.Range.UsageMax)
                    : (cbc.NotRange.Usage == cu);
                if (match) {
                    spec.hasCharging = true;
                    spec.chargingIsButton = true;
                    spec.chargingUsagePage = cbc.UsagePage;
                    spec.chargingUsage = cu;
                    spec.chargingLinkCollection = cbc.LinkCollection;
                    break;
                }
            }
        }

        outSpecs.push_back(spec);
    }
}

HANDLE OpenHidForReport(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) return h;
    h = CreateFileW(path.c_str(), GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) return h;
    return CreateFileW(path.c_str(), 0,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
}

DeviceTransport InferHidTransport(const std::wstring& path, const std::string& nameLower) {
    std::string pLow = ToLowerAscii(WideToUtf8(path));
    if (pLow.find("{00001124-") != std::string::npos || pLow.find("{00001812-") != std::string::npos) {
        return DeviceTransport::Bluetooth;
    }
    if (ContainsAny(nameLower, {"2.4g", "wireless", "dongle", "receiver", "rf", "lightspeed", "hyperspeed", "slipstream"})) {
        return DeviceTransport::Dongle24G;
    }
    return DeviceTransport::Usb;
}

void ScanHidDevices(std::vector<DeviceBatteryInfo>& out,
                    const std::unordered_map<std::string, size_t>& btIndexByContainerId) {
    GUID hidGuid{};
    HidD_GetHidGuid(&hidGuid);
    HDEVINFO devSet = SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devSet == INVALID_HANDLE_VALUE) return;

    struct HidCandidate {
        std::wstring path;
        USHORT vid = 0;
        USHORT pid = 0;
        USHORT usagePage = 0;
        USHORT usage = 0;
        USHORT inLen = 0;
        USHORT outLen = 0;
        USHORT featLen = 0;
        std::string prodName;
        std::string containerId;
        std::vector<std::string> osCategories;
        std::vector<StdHidBatterySpec> stdSpecs;
    };
    std::vector<HidCandidate> candidates;
    std::unordered_map<uint32_t, std::string> bestNameByVidPid;
    std::unordered_map<std::string, DeviceCategory> hidHintByCid;
    std::unordered_set<std::string> containerHasInputPeripheral;

    SP_DEVICE_INTERFACE_DATA did{};
    did.cbSize = sizeof(did);
    std::vector<BYTE> detailBuf;
    for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(devSet, nullptr, &hidGuid, idx, &did); ++idx) {
        DWORD reqSize = 0;
        SetupDiGetDeviceInterfaceDetailW(devSet, &did, nullptr, 0, &reqSize, nullptr);
        if (reqSize < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;

        if (detailBuf.size() < reqSize) detailBuf.resize(reqSize);
        std::fill(detailBuf.begin(), detailBuf.begin() + reqSize, 0);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detailBuf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

        SP_DEVINFO_DATA devInfoData{};
        devInfoData.cbSize = sizeof(devInfoData);
        if (!SetupDiGetDeviceInterfaceDetailW(devSet, &did, detail, reqSize, nullptr, &devInfoData)) {
            continue;
        }

        std::string containerId;
        std::vector<std::string> osCategories;
        if (devInfoData.DevInst != 0) {
            ReadDevNodeGuidString(devInfoData.DevInst, kDevPkeyContainerId, containerId);
            ReadContainerCategoriesWithAncestors(devInfoData.DevInst, osCategories);
        }

        HANDLE hMeta = CreateFileW(detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, OPEN_EXISTING, 0, nullptr);
        if (hMeta == INVALID_HANDLE_VALUE) continue;

        HIDD_ATTRIBUTES attr{};
        attr.Size = sizeof(attr);
        bool gotAttr = HidD_GetAttributes(hMeta, &attr) != FALSE;

        HIDP_CAPS caps{};
        bool gotCaps = false;
        std::vector<StdHidBatterySpec> stdSpecs;
        PHIDP_PREPARSED_DATA ppd = nullptr;
        if (HidD_GetPreparsedData(hMeta, &ppd) && ppd) {
            if (HidP_GetCaps(ppd, &caps) == HIDP_STATUS_SUCCESS) {
                gotCaps = true;
                if (caps.FeatureReportByteLength > 1 && caps.NumberFeatureValueCaps > 0) {
                    ExtractStdHidBatterySpecsForType(ppd, HidP_Feature,
                                                     caps.NumberFeatureValueCaps,
                                                     caps.NumberFeatureButtonCaps,
                                                     stdSpecs);
                }
                if (caps.InputReportByteLength > 1 && caps.NumberInputValueCaps > 0) {
                    ExtractStdHidBatterySpecsForType(ppd, HidP_Input,
                                                     caps.NumberInputValueCaps,
                                                     caps.NumberInputButtonCaps,
                                                     stdSpecs);
                }
            }
            HidD_FreePreparsedData(ppd);
        }

        std::string prodName;
        wchar_t prodBuf[256]{};
        if (HidD_GetProductString(hMeta, prodBuf, sizeof(prodBuf))) {
            prodName = TrimAscii(WideToUtf8(prodBuf));
        }
        CloseHandle(hMeta);

        if (!gotAttr || !gotCaps) continue;
        uint32_t vp = (static_cast<uint32_t>(attr.VendorID) << 16) | attr.ProductID;
        if (!prodName.empty() && bestNameByVidPid.find(vp) == bestNameByVidPid.end()) {
            bestNameByVidPid[vp] = prodName;
        }

        if (!containerId.empty() && caps.UsagePage == 0x0001) {
            if (caps.Usage == 0x0006) {
                containerHasInputPeripheral.insert(containerId);
                hidHintByCid.try_emplace(containerId, DeviceCategory::Keyboard);
            } else if (caps.Usage == 0x0002) {
                containerHasInputPeripheral.insert(containerId);
                hidHintByCid.try_emplace(containerId, DeviceCategory::Mouse);
            } else if (caps.Usage == 0x0004 || caps.Usage == 0x0005) {
                containerHasInputPeripheral.insert(containerId);
                hidHintByCid.try_emplace(containerId, DeviceCategory::Gamepad);
            }
        }

        bool isRoyuan = (attr.VendorID == 0x3151 && caps.UsagePage == 0xFFFF && caps.Usage == 0x0002 && caps.FeatureReportByteLength == 65);
        bool isCompx = (caps.UsagePage == 0xFF02 && caps.Usage == 0x0002 && caps.OutputReportByteLength == 17 && caps.InputReportByteLength == 17);
        bool isStdBatt = !stdSpecs.empty();
        bool isAudioPresence = (caps.UsagePage == 0x000C && attr.VendorID != 0x3151 && IsLikelyWirelessAudioHid(prodName));

        if (isRoyuan || isCompx || isStdBatt || isAudioPresence) {
            candidates.push_back({
                detail->DevicePath,
                attr.VendorID,
                attr.ProductID,
                caps.UsagePage,
                caps.Usage,
                caps.InputReportByteLength,
                caps.OutputReportByteLength,
                caps.FeatureReportByteLength,
                std::move(prodName),
                std::move(containerId),
                std::move(osCategories),
                std::move(stdSpecs)
            });
        }
    }
    SetupDiDestroyDeviceInfoList(devSet);

    std::unordered_set<uint32_t> reportedVidPidWithBatt;
    std::unordered_set<std::string> reportedContainersWithBatt;
    std::unordered_set<uint32_t> reportedAudioPresence;

    auto resolveName = [&](const HidCandidate& c, const char* fallback) {
        uint32_t vp = (static_cast<uint32_t>(c.vid) << 16) | c.pid;
        if (!c.prodName.empty()) return c.prodName;
        auto it = bestNameByVidPid.find(vp);
        if (it != bestNameByVidPid.end() && !it->second.empty()) return it->second;
        return std::string(fallback);
    };

    auto lookupHidHint = [&](const std::string& cid) -> DeviceCategory {
        if (cid.empty()) return DeviceCategory::Other;
        auto it = hidHintByCid.find(cid);
        return (it != hidHintByCid.end()) ? it->second : DeviceCategory::Other;
    };

    // Pass 1: Active battery telemetry protocols (Royuan/Ajazz, Compx, Universal Standard HID)
    for (const auto& c : candidates) {
        uint32_t vp = (static_cast<uint32_t>(c.vid) << 16) | c.pid;

        // 1) Royuan / SoniX / Ajazz VID 0x3151
        if (c.vid == 0x3151 && c.usagePage == 0xFFFF && c.usage == 0x0002 && c.featLen == 65) {
            HANDLE h = CreateFileW(c.path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE) continue;

            std::vector<BYTE> cmd(65, 0);
            cmd[0] = 0x00;
            cmd[1] = 0xF7;
            if (HidD_SetFeature(h, cmd.data(), 65)) {
                Sleep(35);
                std::vector<BYTE> resp(65, 0);
                resp[0] = 0x00;
                if (HidD_GetFeature(h, resp.data(), 65)) {
                    int mouseBatt = (resp[3] >= 1 && resp[3] <= 100 && resp[4] != 0xFF) ? static_cast<int>(resp[3]) : -1;
                    int kbdBatt = (resp[2] >= 1 && resp[2] <= 100 && resp[4] != 0xFF) ? static_cast<int>(resp[2]) : -1;
                    if (mouseBatt < 0 && resp[1] == 0x40 && resp[4] >= 1 && resp[4] <= 100) {
                        mouseBatt = static_cast<int>(resp[4]);
                    }
                    bool charging = (resp[5] == 1);

                    if (mouseBatt >= 0) {
                        std::string nm = resolveName(c, "Wireless Mouse 2.4G");
                        DeviceCategory cat = ResolveDeviceCategory(nm, c.osCategories, 0, lookupHidHint(c.containerId), DeviceCategory::Mouse);
                        char idBuf[32]{};
                        std::snprintf(idBuf, sizeof(idBuf), "hid:%04X:%04X:m", c.vid, c.pid);
                        out.push_back({
                            idBuf,
                            nm,
                            cat,
                            DeviceTransport::Dongle24G,
                            mouseBatt,
                            charging,
                            true,
                            charging ? "Mengisi daya • 2.4 GHz" : "2.4 GHz"
                        });
                        reportedVidPidWithBatt.insert(vp);
                        if (!c.containerId.empty()) reportedContainersWithBatt.insert(c.containerId);
                    } else if (kbdBatt >= 0) {
                        std::string nm = resolveName(c, "Wireless Keyboard 2.4G");
                        char idBuf[32]{};
                        std::snprintf(idBuf, sizeof(idBuf), "hid:%04X:%04X:k", c.vid, c.pid);
                        out.push_back({
                            idBuf,
                            nm,
                            DeviceCategory::Keyboard,
                            DeviceTransport::Dongle24G,
                            kbdBatt,
                            charging,
                            true,
                            charging ? "Mengisi daya • 2.4 GHz" : "2.4 GHz"
                        });
                        reportedVidPidWithBatt.insert(vp);
                        if (!c.containerId.empty()) reportedContainersWithBatt.insert(c.containerId);
                    }
                }
            }
            CloseHandle(h);
            continue;
        }

        // 2) Compx / Nordic 17-byte 2.4G HID protocol (VXE, ATK, Lamzu, Pulsar, Attack Shark)
        if (c.usagePage == 0xFF02 && c.usage == 0x0002 && c.outLen == 17 && c.inLen == 17) {
            HANDLE h = CreateFileW(c.path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
            if (h == INVALID_HANDLE_VALUE) continue;

            HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (ev) {
                BYTE outBuf[17]{};
                outBuf[0] = 0x08;
                outBuf[1] = 0x04;
                outBuf[16] = 0x49;

                OVERLAPPED ovW{};
                ovW.hEvent = ev;
                DWORD written = 0;
                BOOL wOk = WriteFile(h, outBuf, sizeof(outBuf), &written, &ovW);
                if (!wOk && GetLastError() == ERROR_IO_PENDING) {
                    if (WaitForSingleObject(ev, 150) == WAIT_OBJECT_0) {
                        wOk = GetOverlappedResult(h, &ovW, &written, FALSE);
                    } else {
                        CancelIo(h);
                        GetOverlappedResult(h, &ovW, &written, TRUE);
                    }
                }

                if (wOk) {
                    ResetEvent(ev);
                    BYTE inBuf[17]{};
                    OVERLAPPED ovR{};
                    ovR.hEvent = ev;
                    DWORD readBytes = 0;
                    BOOL rOk = ReadFile(h, inBuf, sizeof(inBuf), &readBytes, &ovR);
                    if (!rOk && GetLastError() == ERROR_IO_PENDING) {
                        if (WaitForSingleObject(ev, 160) == WAIT_OBJECT_0) {
                            rOk = GetOverlappedResult(h, &ovR, &readBytes, FALSE);
                        } else {
                            CancelIo(h);
                            GetOverlappedResult(h, &ovR, &readBytes, TRUE);
                        }
                    }
                    if (rOk && readBytes >= 8 && inBuf[0] == 0x08 && inBuf[1] == 0x04 && inBuf[6] <= 100) {
                        int pct = static_cast<int>(inBuf[6]);
                        bool chg = (inBuf[7] == 1);
                        std::string nm = resolveName(c, "Wireless 2.4G");
                        char idBuf[32]{};
                        std::snprintf(idBuf, sizeof(idBuf), "hid:%04X:%04X", c.vid, c.pid);
                        out.push_back({
                            idBuf,
                            nm,
                            ResolveDeviceCategory(nm, c.osCategories, 0, lookupHidHint(c.containerId), DeviceCategory::Mouse),
                            DeviceTransport::Dongle24G,
                            pct,
                            chg,
                            true,
                            chg ? "Mengisi daya • 2.4 GHz" : "2.4 GHz"
                        });
                        reportedVidPidWithBatt.insert(vp);
                        if (!c.containerId.empty()) reportedContainersWithBatt.insert(c.containerId);
                    }
                }
                CloseHandle(ev);
            }
            CloseHandle(h);
            continue;
        }

        // 3) Universal Standard HID Battery (Feature & Input reports across any collection, incl. BT HID & USB/2.4G)
        if (!c.stdSpecs.empty()) {
            if (!c.containerId.empty() && reportedContainersWithBatt.count(c.containerId)) continue;
            if (c.containerId.empty() && reportedVidPidWithBatt.count(vp)) continue;

            if (!c.containerId.empty()) {
                auto btIt = btIndexByContainerId.find(c.containerId);
                if (btIt != btIndexByContainerId.end() && out[btIt->second].batteryPercent >= 0) {
                    reportedContainersWithBatt.insert(c.containerId);
                    continue;
                }
            }

            HANDLE h = OpenHidForReport(c.path);
            if (h == INVALID_HANDLE_VALUE) continue;

            PHIDP_PREPARSED_DATA ppd = nullptr;
            if (HidD_GetPreparsedData(h, &ppd) && ppd) {
                HIDP_CAPS caps{};
                if (HidP_GetCaps(ppd, &caps) == HIDP_STATUS_SUCCESS) {
                    int pct = -1;
                    bool charging = false;
                    for (const auto& spec : c.stdSpecs) {
                        ULONG repLen = (spec.reportType == HidP_Feature)
                            ? caps.FeatureReportByteLength
                            : caps.InputReportByteLength;
                        if (repLen < 2) continue;

                        std::vector<BYTE> rep(repLen, 0);
                        rep[0] = spec.reportId;
                        BOOL ok = (spec.reportType == HidP_Feature)
                            ? HidD_GetFeature(h, rep.data(), repLen)
                            : HidD_GetInputReport(h, rep.data(), repLen);
                        if (!ok) continue;

                        ULONG rawVal = 0;
                        if (HidP_GetUsageValue(spec.reportType, spec.usagePage, spec.linkCollection,
                                               spec.usage, &rawVal, ppd,
                                               reinterpret_cast<PCHAR>(rep.data()), repLen) != HIDP_STATUS_SUCCESS) {
                            continue;
                        }

                        LONG minV = spec.logicalMin;
                        LONG maxV = spec.logicalMax;
                        if (maxV <= minV) {
                            minV = 0;
                            maxV = 100;
                        }
                        int64_t val64 = static_cast<int64_t>(rawVal);
                        if (val64 < minV || val64 > maxV) continue;

                        pct = std::clamp(static_cast<int>(((val64 - minV) * 100) / (maxV - minV)), 0, 100);

                        if (spec.hasCharging) {
                            if (!spec.chargingIsButton) {
                                ULONG cVal = 0;
                                if (HidP_GetUsageValue(spec.reportType, spec.chargingUsagePage, spec.chargingLinkCollection,
                                                       spec.chargingUsage, &cVal, ppd,
                                                       reinterpret_cast<PCHAR>(rep.data()), repLen) == HIDP_STATUS_SUCCESS) {
                                    charging = (cVal != 0);
                                }
                            } else {
                                ULONG uCount = 8;
                                USAGE uList[8]{};
                                if (HidP_GetUsages(spec.reportType, spec.chargingUsagePage, spec.chargingLinkCollection,
                                                   uList, &uCount, ppd,
                                                   reinterpret_cast<PCHAR>(rep.data()), repLen) == HIDP_STATUS_SUCCESS) {
                                    for (ULONG ui = 0; ui < uCount; ++ui) {
                                        if (uList[ui] == spec.chargingUsage) {
                                            charging = true;
                                            break;
                                        }
                                    }
                                }
                            }
                        }
                        break;
                    }

                    if (pct >= 0) {
                        DeviceCategory hidHint = lookupHidHint(c.containerId);
                        auto btIt = !c.containerId.empty() ? btIndexByContainerId.find(c.containerId) : btIndexByContainerId.end();
                        if (btIt != btIndexByContainerId.end()) {
                            auto& btDev = out[btIt->second];
                            btDev.batteryPercent = pct;
                            if (charging) btDev.isCharging = true;
                            btDev.statusDetail = btDev.isCharging ? "Mengisi daya • Bluetooth" : "Bluetooth";
                            if (btDev.category == DeviceCategory::Other) {
                                btDev.category = ResolveDeviceCategory(btDev.name, c.osCategories, 0, hidHint, DeviceCategory::Other);
                            }
                        } else {
                            std::string nm = resolveName(c, "HID Battery Device");
                            std::string nmLow = ToLowerAscii(nm);
                            DeviceTransport tr = InferHidTransport(c.path, nmLow);
                            std::string idStr;
                            if (!c.containerId.empty()) {
                                idStr = "hid:" + c.containerId;
                            } else {
                                char idBuf[32]{};
                                std::snprintf(idBuf, sizeof(idBuf), "hid:%04X:%04X", c.vid, c.pid);
                                idStr = idBuf;
                            }
                            const char* trLabel = (tr == DeviceTransport::Bluetooth) ? "Bluetooth"
                                                : (tr == DeviceTransport::Dongle24G) ? "2.4 GHz"
                                                                                     : "USB";
                            std::string status = charging
                                ? (std::string("Mengisi daya • ") + trLabel)
                                : std::string(trLabel);
                            out.push_back({
                                idStr,
                                nm,
                                ResolveDeviceCategory(nm, c.osCategories, 0, hidHint, DeviceCategory::Other),
                                tr,
                                pct,
                                charging,
                                true,
                                std::move(status)
                            });
                        }
                        reportedVidPidWithBatt.insert(vp);
                        if (!c.containerId.empty()) reportedContainersWithBatt.insert(c.containerId);
                    }
                }
                HidD_FreePreparsedData(ppd);
            }
            CloseHandle(h);
        }
    }

    // Pass 2: Wireless 2.4G audio headsets/soundbars without HID battery telemetry (e.g., Rexus Daxa Gaea TS2)
    for (const auto& c : candidates) {
        if (c.usagePage != 0x000C || c.vid == 0x3151) continue;
        uint32_t vp = (static_cast<uint32_t>(c.vid) << 16) | c.pid;
        if (!c.containerId.empty()) {
            if (reportedContainersWithBatt.count(c.containerId) ||
                btIndexByContainerId.count(c.containerId) ||
                containerHasInputPeripheral.count(c.containerId)) {
                continue;
            }
        }
        if (reportedVidPidWithBatt.count(vp) || reportedAudioPresence.count(vp)) continue;
        if (!IsLikelyWirelessAudioHid(c.prodName)) continue;

        reportedAudioPresence.insert(vp);
        char idBuf[32]{};
        std::snprintf(idBuf, sizeof(idBuf), "hid:%04X:%04X", c.vid, c.pid);
        out.push_back({
            idBuf,
            c.prodName,
            ResolveDeviceCategory(c.prodName, c.osCategories, 0, DeviceCategory::Other, DeviceCategory::Headset),
            DeviceTransport::Dongle24G,
            -1,
            false,
            true,
            "Terhubung (2.4G)"
        });
    }
}

XInputGetBatteryInformationFn ResolveXInputBatteryFn() {
    static XInputGetBatteryInformationFn s_fn = []() -> XInputGetBatteryInformationFn {
        HMODULE hXInput = LoadLibraryW(L"xinput1_4.dll");
        if (!hXInput) hXInput = LoadLibraryW(L"xinput1_3.dll");
        if (!hXInput) return nullptr;
        return reinterpret_cast<XInputGetBatteryInformationFn>(
            GetProcAddress(hXInput, "XInputGetBatteryInformation"));
    }();
    return s_fn;
}

void ScanXInputGamepads(std::vector<DeviceBatteryInfo>& out) {
    auto getBatt = ResolveXInputBatteryFn();
    if (!getBatt) return;
    for (DWORD idx = 0; idx < 4; ++idx) {
        XInputBatteryInfoNative bi{};
        if (getBatt(idx, 0 /* BATTERY_DEVTYPE_GAMEPAD */, &bi) == ERROR_SUCCESS &&
            bi.BatteryType != 0x00 /* BATTERY_TYPE_DISCONNECTED */) {
            int pct = -1;
            if (bi.BatteryType != 0x01 /* WIRED */ && bi.BatteryType != 0xFF) {
                switch (bi.BatteryLevel) {
                    case 0: pct = 10; break;
                    case 1: pct = 30; break;
                    case 2: pct = 65; break;
                    case 3: pct = 95; break;
                    default: pct = -1; break;
                }
            }
            char idBuf[24]{};
            char nmBuf[32]{};
            std::snprintf(idBuf, sizeof(idBuf), "xinput:%lu", idx);
            std::snprintf(nmBuf, sizeof(nmBuf), "Controller #%lu", idx + 1);
            out.push_back({
                idBuf,
                nmBuf,
                DeviceCategory::Gamepad,
                DeviceTransport::XInput,
                pct,
                bi.BatteryType == 0x01,
                true,
                bi.BatteryType == 0x01 ? "Kabel USB" : "Wireless Controller"
            });
        }
    }
}

} // namespace

DeviceBatteryService::~DeviceBatteryService() {
    Shutdown();
}

DeviceBatteryInfo DeviceBatteryService::ReadLaptopBatterySync() {
    DeviceBatteryInfo info;
    info.id = "laptop:internal";
    info.name = "Laptop";
    info.category = DeviceCategory::Laptop;
    info.transport = DeviceTransport::Internal;
    info.isConnected = true;

    SYSTEM_POWER_STATUS sps{};
    if (!GetSystemPowerStatus(&sps)) {
        info.batteryPercent = -1;
        info.statusDetail = "AC Power";
        return info;
    }

    bool hasBatt = ((sps.BatteryFlag & 128) == 0) && (sps.BatteryLifePercent <= 100);
    info.isCharging = (sps.ACLineStatus == 1);
    info.batteryPercent = hasBatt ? std::clamp<int>(sps.BatteryLifePercent, 0, 100) : -1;

    if (!hasBatt) {
        info.statusDetail = info.isCharging ? "Daya AC" : "Desktop";
    } else if (info.isCharging) {
        info.statusDetail = (info.batteryPercent >= 100) ? "Terisi Penuh" : "Mengisi daya";
    } else if (sps.BatteryLifeTime != 0xFFFFFFFF && sps.BatteryLifeTime > 60) {
        DWORD mins = sps.BatteryLifeTime / 60;
        DWORD h = mins / 60;
        DWORD m = mins % 60;
        char buf[32]{};
        if (h > 0) std::snprintf(buf, sizeof(buf), "%luj %lum tersisa", h, m);
        else std::snprintf(buf, sizeof(buf), "%lum tersisa", m);
        info.statusDetail = buf;
    } else {
        info.statusDetail = "Baterai";
    }
    return info;
}

void DeviceBatteryService::Initialize(HWND notifyHwnd, UINT msgDevicesUpdated, UINT msgDeviceOsd) {
    std::lock_guard<std::mutex> lk(_loopMutex);
    if (_worker.joinable()) return;
    _notifyHwnd = notifyHwnd;
    _msgDevicesUpdated = msgDevicesUpdated;
    _msgDeviceOsd = msgDeviceOsd;
    _stopRequested = false;
    _laptop = ReadLaptopBatterySync();
    _worker = std::thread(&DeviceBatteryService::WorkerLoop, this);
}

void DeviceBatteryService::Shutdown() {
    {
        std::lock_guard<std::mutex> lk(_loopMutex);
        _stopRequested = true;
    }
    _loopCv.notify_all();
    if (_worker.joinable()) {
        _worker.join();
    }
}

void DeviceBatteryService::SetExpandedDevicesTab(bool active) {
    bool trigger = false;
    {
        std::lock_guard<std::mutex> lk(_loopMutex);
        if (_expandedTab != active) {
            _expandedTab = active;
            if (active) {
                _wakeRequested = true;
                trigger = true;
            }
        }
    }
    if (trigger) _loopCv.notify_all();
}

void DeviceBatteryService::SetBackgroundScanEnabled(bool enabled) {
    bool trigger = false;
    {
        std::lock_guard<std::mutex> lk(_loopMutex);
        if (_backgroundScanEnabled != enabled) {
            _backgroundScanEnabled = enabled;
            if (enabled) {
                _wakeRequested = true;
                trigger = true;
            }
        }
    }
    if (trigger) _loopCv.notify_all();
}

void DeviceBatteryService::SetOsdPreferences(bool showConnectOsd, bool showLowBatteryAlert) {
    _showConnectOsd.store(showConnectOsd);
    _showLowBatteryAlert.store(showLowBatteryAlert);
}

void DeviceBatteryService::TriggerImmediateScan(bool fromDeviceChange) {
    {
        std::lock_guard<std::mutex> lk(_loopMutex);
        if (fromDeviceChange) {
            _pendingDeviceChange = true;
            _deviceChangeTick = GetTickCount64();
        } else {
            _wakeRequested = true;
        }
    }
    _loopCv.notify_all();
}

std::vector<DeviceBatteryInfo> DeviceBatteryService::LatestDevices() const {
    std::lock_guard<std::mutex> lk(_dataMutex);
    return _devices;
}

DeviceBatteryInfo DeviceBatteryService::LaptopBattery() const {
    std::lock_guard<std::mutex> lk(_dataMutex);
    return _laptop;
}

void DeviceBatteryService::PostConnectEvent(const DeviceConnectEvent& evt) {
    if (!_notifyHwnd || !_msgDeviceOsd || !IsWindow(_notifyHwnd)) return;
    auto* copy = new DeviceConnectEvent(evt);
    if (!PostMessageW(_notifyHwnd, _msgDeviceOsd, 0, reinterpret_cast<LPARAM>(copy))) {
        delete copy;
    }
}

void DeviceBatteryService::WorkerLoop() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    bool runInitial = false;
    {
        std::lock_guard<std::mutex> lk(_loopMutex);
        runInitial = _backgroundScanEnabled || _expandedTab;
    }
    if (runInitial) {
        PerformScan(false);
    }

    while (true) {
        bool allowEvents = true;
        {
            std::unique_lock<std::mutex> lk(_loopMutex);
            if (_stopRequested) break;

            if (!_backgroundScanEnabled && !_expandedTab) {
                _loopCv.wait(lk, [&]() {
                    return _stopRequested || _backgroundScanEnabled || _expandedTab;
                });
                if (_stopRequested) break;
            }

            int waitMs = _expandedTab ? 10000 : 45000;
            if (_pendingDeviceChange) {
                ULONGLONG elapsed = GetTickCount64() - _deviceChangeTick;
                if (elapsed < 700ULL) {
                    waitMs = static_cast<int>(700ULL - elapsed);
                } else {
                    _pendingDeviceChange = false;
                    _wakeRequested = true;
                }
            }

            if (!_wakeRequested) {
                _loopCv.wait_for(lk, std::chrono::milliseconds(waitMs), [&]() {
                    return _stopRequested || _wakeRequested || _pendingDeviceChange;
                });
            }
            if (_stopRequested) break;

            if (_pendingDeviceChange) {
                ULONGLONG elapsed = GetTickCount64() - _deviceChangeTick;
                if (elapsed < 700ULL) {
                    continue;
                }
                _pendingDeviceChange = false;
            }
            _wakeRequested = false;
            allowEvents = _baselineInitialized;
        }

        PerformScan(allowEvents);
    }

    winrt::uninit_apartment();
}

void DeviceBatteryService::PerformScan(bool allowEvents) {
    DeviceBatteryInfo laptop = ReadLaptopBatterySync();
    std::vector<DeviceBatteryInfo> list;
    list.push_back(laptop);

    std::unordered_map<std::string, size_t> btIndexByContainerId;
    ScanBluetoothDevices(list, btIndexByContainerId);
    ScanHidDevices(list, btIndexByContainerId);
    ScanXInputGamepads(list);

    std::unordered_map<std::string, DeviceBatteryInfo> curById;
    for (const auto& d : list) {
        if (d.id != "laptop:internal") {
            curById[d.id] = d;
        }
    }

    if (_baselineInitialized && allowEvents) {
        for (const auto& [id, d] : curById) {
            bool isNew = (_prevById.find(id) == _prevById.end());
            if (isNew && _showConnectOsd.load()) {
                PostConnectEvent({
                    d.id, d.name, d.category, d.transport, d.batteryPercent, d.isCharging, false
                });
            }
            if (d.batteryPercent >= 1 && d.batteryPercent <= 15 && !d.isCharging) {
                if (_lowBatteryAlerted.find(id) == _lowBatteryAlerted.end()) {
                    _lowBatteryAlerted.insert(id);
                    if (_showLowBatteryAlert.load() && !isNew) {
                        PostConnectEvent({
                            d.id, d.name, d.category, d.transport, d.batteryPercent, false, true
                        });
                    }
                }
            } else if (d.batteryPercent > 20 || d.isCharging) {
                _lowBatteryAlerted.erase(id);
            }
        }
    } else {
        for (const auto& [id, d] : curById) {
            if (d.batteryPercent >= 1 && d.batteryPercent <= 15 && !d.isCharging) {
                _lowBatteryAlerted.insert(id);
            }
        }
        _baselineInitialized = true;
    }

    // Prune disconnected devices from _lowBatteryAlerted
    for (auto it = _lowBatteryAlerted.begin(); it != _lowBatteryAlerted.end(); ) {
        if (curById.find(*it) == curById.end()) it = _lowBatteryAlerted.erase(it);
        else ++it;
    }

    _prevById = std::move(curById);

    {
        std::lock_guard<std::mutex> lk(_dataMutex);
        _laptop = laptop;
        _devices = std::move(list);
    }

    if (_notifyHwnd && _msgDevicesUpdated && IsWindow(_notifyHwnd)) {
        PostMessageW(_notifyHwnd, _msgDevicesUpdated, 0, 0);
    }
}

} // namespace pn
