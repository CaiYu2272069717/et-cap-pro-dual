#pragma once

namespace etcap {

// Public verification key only (Pro V1 Special Edition RSA-2048).
// Private issuer key is kept locally in keys/prov1_special_private.pem and must never be packaged.
inline constexpr char kApplicationLicensePublicModulusBase64[] =
    "olZezcuLSsbvvyr64OJkklL5b8wSPsOngWLY9MIAopeJZZyP7OGGTs9CBonvjzvK"
    "tSxGVu8yvzYAoJ8vnVGZuv2vrrzKb+icwDlpDfyyFSufwr0ZsWv9oLDQJMhEJFAG"
    "7S2owADfOyxWqbQtzcp1rwhd/byvGiJGAxfSi4CbOdJyoaSs8WP0AiUlOawDoieT"
    "SHfWiycwDEJPzbvs/ruPtiOuuI4Hb5YW0q4YyHjWK2zAYIg61WxzrAi7PW9mRynW"
    "8qh+sj8X02yD21slvj3s2MTLES3geO4Vv+P/RxOHHcWJH5R9JHJyYm4KCuS6IPAG"
    "9NnDSaG/Vwfbjt+RiT3EAQ==";
inline constexpr char kApplicationLicensePublicExponentBase64[] = "AQAB";

} // namespace etcap
