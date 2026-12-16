#pragma once
// Enroll only after independent review of final, signed files. Empty pins
// deliberately disable maintenance. No run-time overrides or test identities.
namespace hub::release {
inline constexpr wchar_t publisher[]=L"";
inline constexpr wchar_t projectCert[]=L""; // SHA256 of DER leaf
inline constexpr wchar_t microsoftCert[]=L"";
inline constexpr wchar_t driverCert[]=L"";
inline constexpr wchar_t inf[]=L"", dll[]=L"", cat[]=L"";
inline constexpr wchar_t store[]=L"", apply[]=L"", node[]=L"";
inline constexpr wchar_t installer[]=L""; // enrolled in sender after signing helper
}
