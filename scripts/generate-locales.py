#!/usr/bin/env python3
"""Generate native/nt/locale_records.inc and native/nt/geo_regions.inc: what Windows says of each language and region.

The names, patterns and symbols come from the Unicode CLDR (Unicode-3.0, see LICENSES/Unicode-3.0.txt), release 49.1.0 of
https://github.com/unicode-org/cldr-json, in its archive cldr-49.1.0-json-full.zip with the SHA-256
a93c09360f999c13439ae0fe6a10bf6c6e41cd95180180d99fd02abcc339f014. The patterns are rewritten the way Windows writes its pictures. What
CLDR does not know is in the tables here: the numbers Microsoft's documentation gives to regions, the three-letter abbreviations of
languages, the dialling codes and the code pages of the time before Unicode.

usage: generate-locales.py CLDR_ZIP NT_FOLDER
"""
import json
import re
import sys
import zipfile
from pathlib import Path

# The kinds of information of a record in their order, as winnls.h numbers them.
FIELDS = {
    "name": 0x5C, "language": 0x1001, "country": 0x1002, "display": 0x72, "native_language": 0x4, "native_country": 0x8, "native_display": 0x73,
    "abbreviated_language": 0x3, "abbreviated_country": 0x7, "country_code": 0x5, "iso_language": 0x59, "iso_country": 0x5A,
    "iso_language3": 0x67, "iso_country3": 0x68, "geo": 0x5B, "oem_page": 0xB, "ansi_page": 0x1004, "mac_page": 0x1011,
    "ebcdic_page": 0x1012, "list": 0xC, "measure": 0xD, "decimal": 0xE, "thousand": 0xF, "grouping": 0x10, "native_digits": 0x13,
    "digit_substitution": 0x1014, "currency": 0x14, "currency_code": 0x15, "money_decimal": 0x16, "money_thousand": 0x17,
    "money_grouping": 0x18, "money_digits": 0x19, "money_order": 0x1B, "money_negative": 0x1C, "date_separator": 0x1D,
    "time_separator": 0x1E, "short_date": 0x1F, "long_date": 0x20, "time": 0x1003, "short_time": 0x79, "year_month": 0x1006,
    "month_day": 0x78, "am": 0x28, "pm": 0x29, "currency_name": 0x1007, "native_currency_name": 0x1008, "calendar": 0x1009,
    "paper": 0x100A, "first_day": 0x100C, "first_week": 0x100D, "nan": 0x69, "infinity": 0x6A, "negative_infinity": 0x6B, "scripts": 0x6C,
    "parent": 0x6D, "console": 0x6E, "reading": 0x70, "negative_percent": 0x74, "positive_percent": 0x75, "percent": 0x76, "permille": 0x77,
    "opentype": 0x7A,
}
LISTS = {"day": (0x2A, 7), "short_day": (0x31, 7), "shortest_day": (0x60, 7), "month": (0x38, 12), "short_month": (0x44, 12)}
# Not numbers of Windows: the month names inside a date, asked for with a flag, where they differ from those that stand alone.
GENITIVE = {"genitive_month": (0x2000, 12), "short_genitive_month": (0x2010, 12)}
# Nor these: the era of our time and the calendar's own name.
CALENDAR = (0x2020, 2)

GEO = """AG 2 AF 3 DZ 4 AZ 5 AL 6 AM 7 AD 8 AO 9 AS 10 AR 11 AU 12 AT 14 BH 17 BB 18 BW 19 BM 20 BE 21 BS 22 BD 23 BZ 24 BA 25 BO 26 MM 27 BJ 28
BY 29 SB 30 BR 32 BT 34 BG 35 BN 37 BI 38 CA 39 KH 40 TD 41 LK 42 CG 43 CD 44 CN 45 CL 46 CM 49 KM 50 CO 51 CR 54 CF 55 CU 56 CV 57 CY 59 DK 61
DJ 62 DM 63 DO 65 EC 66 EG 67 IE 68 GQ 69 EE 70 ER 71 SV 72 ET 73 CZ 75 FI 77 FJ 78 FM 80 FO 81 FR 84 GM 86 GA 87 GE 88 GH 89 GI 90 GD 91 GL 93
DE 94 GR 98 GT 99 GN 100 GY 101 HT 103 HK 104 HN 106 HR 108 HU 109 IS 110 ID 111 IN 113 IO 114 IR 116 IL 117 IT 118 CI 119 IQ 121 JP 122 JM 124
JO 126 KE 129 KG 130 KP 131 KI 133 KR 134 KW 136 KZ 137 LA 138 LB 139 LV 140 LT 141 LR 142 SK 143 LI 145 LS 146 LU 147 LY 148 MG 149 MO 151
MD 152 MN 154 MW 156 ML 157 MC 158 MA 159 MU 160 MR 162 MT 163 OM 164 MV 165 MX 166 MY 167 MZ 168 NE 173 VU 174 NG 175 NL 176 NO 177 NP 178
NR 180 SR 181 NI 182 NZ 183 PS 184 PY 185 PE 187 PK 190 PL 191 PA 192 PT 193 PG 194 PW 195 GW 196 QA 197 RE 198 MH 199 RO 200 PH 201 PR 202
RU 203 RW 204 SA 205 PM 206 KN 207 SC 208 ZA 209 SN 210 SI 212 SL 213 SM 214 SG 215 SO 216 ES 217 LC 218 SD 219 SJ 220 SE 221 SY 222 CH 223
AE 224 TT 225 TH 227 TJ 228 TO 231 TG 232 ST 233 TN 234 TR 235 TV 236 TW 237 TM 238 TZ 239 UG 240 UA 241 GB 242 US 244 BF 245 UY 246 UZ 247
VC 248 VE 249 VN 251 VI 252 VA 253 NA 254 WS 259 SZ 260 YE 261 ZM 263 ZW 264 ME 270 RS 271 CW 273 SS 276 AI 300 AQ 301 AW 302 BV 306 KY 307
CX 309 CC 311 CK 312 FK 315 GF 317 PF 318 TF 319 GP 321 GU 322 GG 324 HM 325 JE 328 MQ 330 YT 331 MS 332 NC 334 NU 335 NF 336 MP 337 PN 339
GS 342 SH 343 TK 347 TC 349 VG 351 WF 352 IM 15126 MK 19618 SX 30967 MF 31706 TL 7299303 XK 9914689 AX 10028789 BL 161832015 UM 161832256
BQ 161832258"""
DIALLING = """AF 93 AL 355 DZ 213 AR 54 AM 374 AU 61 AT 43 AZ 994 BH 973 BD 880 BY 375 BE 32 BZ 501 BJ 229 BT 975 BO 591 BA 387 BW 267 BR 55 BN 673
BG 359 KH 855 CM 237 CA 1 CL 56 CN 86 CO 57 CD 243 CI 225 CR 506 HR 385 CU 53 CZ 420 DK 45 DO 1 EC 593 EG 20 SV 503 ER 291 EE 372 ET 251 FO 298
FI 358 FR 33 GE 995 DE 49 GH 233 GR 30 GL 299 GT 502 HT 509 HN 504 HK 852 HU 36 IS 354 IN 91 ID 62 IR 98 IQ 964 IE 353 IL 972 IT 39 JM 1 JP 81
JO 962 KZ 7 KE 254 KR 82 KW 965 KG 996 LA 856 LV 371 LB 961 LS 266 LY 218 LI 423 LT 370 LU 352 MO 853 MK 389 MY 60 MV 960 ML 223 MT 356 MX 52
MD 373 MC 377 MN 976 ME 382 MA 212 MM 95 NA 264 NP 977 NL 31 NZ 64 NI 505 NG 234 NO 47 OM 968 PK 92 PA 507 PY 595 PE 51 PH 63 PL 48 PT 351 PR 1
QA 974 RE 262 RO 40 RU 7 RW 250 SA 966 SN 221 RS 381 SG 65 SK 421 SI 386 SO 252 ZA 27 ES 34 LK 94 SE 46 CH 41 SY 963 TW 886 TJ 992 TZ 255 TH 66
TT 1 TN 216 TR 90 TM 993 UA 380 AE 971 GB 44 US 1 UY 598 UZ 998 VE 58 VN 84 YE 967 ZW 263"""
ABBREVIATIONS = """ar-SA ARA ar-IQ ARI ar-EG ARE ar-LY ARL ar-DZ ARG ar-MA ARM ar-TN ART ar-OM ARO ar-YE ARY ar-SY ARS ar-JO ARJ ar-LB ARB ar-KW ARK
ar-AE ARU ar-BH ARH ar-QA ARQ bg-BG BGR ca-ES CAT ca-ES-valencia VAL zh-TW CHT zh-CN CHS zh-HK ZHH zh-SG ZHI zh-MO ZHM cs-CZ CSY da-DK DAN
de-DE DEU de-CH DES de-AT DEA de-LU DEL de-LI DEC el-GR ELL en-US ENU en-GB ENG en-AU ENA en-CA ENC en-NZ ENZ en-IE ENI en-ZA ENS en-JM ENJ
en-029 ENB en-BZ ENL en-TT ENT en-ZW ENW en-PH ENP en-IN ENN en-MY ENM en-SG ENE en-HK ENH es-ES_tradnl ESP es-ES ESN es-MX ESM es-GT ESG
es-CR ESC es-PA ESA es-DO ESD es-VE ESV es-CO ESO es-PE ESR es-AR ESS es-EC ESF es-CL ESL es-UY ESY es-PY ESZ es-BO ESB es-SV ESE es-HN ESH
es-NI ESI es-PR ESU es-US EST es-CU ESK fi-FI FIN fr-FR FRA fr-BE FRB fr-CA FRC fr-CH FRS fr-LU FRL fr-MC FRM he-IL HEB hu-HU HUN is-IS ISL
it-IT ITA it-CH ITS ja-JP JPN ko-KR KOR nl-NL NLD nl-BE NLB nb-NO NOR nn-NO NON pl-PL PLK pt-BR PTB pt-PT PTG rm-CH RMC ro-RO ROM ro-MD ROD
ru-RU RUS ru-MD RUM hr-HR HRV hr-BA HRB bs-Latn-BA BSB bs-Cyrl-BA BSC sr-Latn-RS SRM sr-Cyrl-RS SRO sr-Latn-BA SRS sr-Cyrl-BA SRN
sr-Latn-ME SRP sr-Cyrl-ME SRQ sr-Latn-CS SRL sr-Cyrl-CS SRB sk-SK SKY sq-AL SQI sv-SE SVE sv-FI SVF th-TH THA tr-TR TRK ur-PK URD ur-IN URI
id-ID IND uk-UA UKR be-BY BEL sl-SI SLV et-EE ETI lv-LV LVI lt-LT LTH tg-Cyrl-TJ TAJ fa-IR FAR vi-VN VIT hy-AM HYE az-Latn-AZ AZE
az-Cyrl-AZ AZC eu-ES EUQ hsb-DE HSB dsb-DE DSB mk-MK MKI tn-ZA TSN tn-BW TSB xh-ZA XHO zu-ZA ZUL af-ZA AFK ka-GE KAT fo-FO FOS hi-IN HIN
mt-MT MLT se-NO SME se-SE SMF se-FI SMG ga-IE IRE ms-MY MSL ms-BN MSB kk-KZ KKZ ky-KG KYR sw-KE SWK tk-TM TUK uz-Latn-UZ UZB uz-Cyrl-UZ UZC
tt-RU TTT bn-IN BNG bn-BD BNB pa-IN PAN pa-Arab-PK PAP gu-IN GUJ or-IN ORI ta-IN TAI ta-LK TAM te-IN TEL kn-IN KDI ml-IN MYM as-IN ASM
mr-IN MAR sa-IN SAN mn-MN MNN mn-Mong-CN MNG mn-Mong-MN MNM bo-CN BOB cy-GB CYM km-KH KHM lo-LA LAO my-MM MYA gl-ES GLC kok-IN KNK
mni-IN MNI sd-Deva-IN SID sd-Arab-PK SIP syr-SY SYR si-LK SIN chr-Cher-US CRE iu-Cans-CA IUS iu-Latn-CA IUK am-ET AMH tzm-Latn-DZ TZA
tzm-Tfng-MA TZM ne-NP NEP ne-IN NEI fy-NL FYN ps-AF PAS fil-PH FPO dv-MV DIV ff-Latn-SN FUL ha-Latn-NG HAU ig-NG IBO yo-NG YOR quz-BO QUB
quz-EC QUE quz-PE QUP nso-ZA NSO ba-RU BAS lb-LU LBX kl-GL KAL ii-CN III arn-CL MPD moh-CA MWK br-FR BRE ug-CN UIG mi-NZ MRI oc-FR OCI
co-FR COS gsw-FR GSW sah-RU SAH qut-GT QUT rw-RW KIN wo-SN WOL prs-AF PRS gd-GB GLA ku-Arab-IQ KUR ti-ET TIR ti-ER TIE haw-US HAW so-SO SOM
gn-PY GRN la-VA LAT ts-ZA TSO st-ZA SOT"""
OPENTYPE = """ar ARA bg BGR ca CAT cs CSY da DAN de DEU el ELL en ENG es ESP fi FIN fr FRA he IWR hu HUN is ISL it ITA ja JAN ko KOR nl NLD nb NOR nn NYN
pl PLK pt PTG ro ROM ru RUS hr HRV sk SKY sq SQI sv SVE th THA tr TRK ur URD id IND uk UKR be BEL sl SLV et ETI lv LVI lt LTH fa FAR vi VIT hy HYE
az AZE eu EUQ mk MKD af AFK ka KAT hi HIN sr SRB bs BOS mt MTS ga IRI ms MLY kk KAZ sw SWK bn BEN pa PAN gu GUJ or ORI ta TAM te TEL kn KAN
ml MAL mr MAR sa SAN mn MNG bo TIB cy WEL km KHM lo LAO my BRM gl GAL si SNH am AMH ne NEP ps PAS dv DIV gd GAE""".split()

# Code pages by language: OEM, ANSI, Macintosh and EBCDIC. A language that came after them has none, which Windows writes as here.
PAGES = {
    (852, 1250, 10029, 870): "cs hu pl ro sk sl hr sq bs-Latn sr-Latn tk hsb dsb",
    (866, 1251, 10007, 20880): "ru uk be ky tt ba sah tg-Cyrl uz-Cyrl az-Cyrl mk mn kk", (855, 1251, 10007, 21025): "sr-Cyrl bs-Cyrl",
    (866, 1251, 10007, 21025): "bg", (737, 1253, 10006, 20273): "el", (857, 1254, 10081, 20905): "tr", (857, 1254, 10081, 500): "az uz",
    (862, 1255, 10005, 500): "he yi", (720, 1256, 10004, 20420): "ar fa ur ug ps prs ku sd-Arab pa-Arab",
    (775, 1257, 10029, 500): "et lv lt", (1258, 1258, 10000, 500): "vi", (874, 874, 10021, 20838): "th", (932, 932, 10001, 20290): "ja",
    (936, 936, 10008, 500): "zh-CN zh-SG", (950, 950, 10002, 500): "zh-TW zh-HK zh-MO", (949, 949, 10003, 20833): "ko",
    (1, 0, 2, 500): """hi hy ka gu ta te kn ml mr sa bn as or pa kok ne sd-Deva si my km lo bo ii dv syr am ti mt mi mn-Mong iu-Cans tzm-Tfng chr
        mni ks nqo dz""",
}
WESTERN = {"en-US": (437, 1252, 10000, 37), "en-GB": (850, 1252, 10000, 20285), "it-IT": (850, 1252, 10000, 20280), "de-DE": (850, 1252, 10000, 20273),
           "fr-FR": (850, 1252, 10000, 20297), "es-ES": (850, 1252, 10000, 20284), "da-DK": (850, 1252, 10000, 20277), "nb-NO": (850, 1252, 10000, 20277),
           "fi-FI": (850, 1252, 10000, 20278), "sv-SE": (850, 1252, 10000, 20278), "is-IS": (850, 1252, 10079, 20871), "en-CA": (850, 1252, 10000, 37),
           "es-US": (850, 1252, 10000, 20284), "es-PR": (850, 1252, 10000, 20284), "pt-BR": (850, 1252, 10000, 500)}

# Where Windows has a pattern CLDR writes in another way for the same language.
OWN = {
    "ja-JP": {"long_date": "yyyy'年'M'月'd'日'", "short_date": "yyyy/MM/dd", "date_separator": "/"},
    "zh-CN": {"long_date": "yyyy'年'M'月'd'日'"}, "zh-TW": {"long_date": "yyyy'年'M'月'd'日'"}, "zh-HK": {"long_date": "yyyy'年'M'月'd'日'"},
    "zh-SG": {"long_date": "yyyy'年'M'月'd'日'"}, "zh-MO": {"long_date": "yyyy'年'M'月'd'日'"},
    "ko-KR": {"short_date": "yyyy-MM-dd", "date_separator": "-"}, "es-ES": {"short_date": "dd/MM/yyyy", "money_negative": "8"},
    "nl-NL": {"short_date": "d-M-yyyy", "date_separator": "-"}, "da-DK": {"short_date": "dd-MM-yyyy", "date_separator": "-"},
    "en-GB": {"long_date": "dd MMMM yyyy"},
    "ru-RU": {"long_date": "d MMMM yyyy 'г.'", "time": "H:mm:ss", "short_time": "H:mm"}, "th-TH": {"long_date": "d MMMM yyyy", "time": "H:mm:ss", "short_time": "H:mm"}, "tr-TR": {"short_date": "d.MM.yyyy"}, "en-US": {"money_negative": "0"}, "en-AU": {"short_date": "d/MM/yyyy"},
}
# Short names of days, from Monday on, and of months, and the whole names of months, where Windows has its own.
OWN_NAMES = {
    "de-DE": {"days": "Mo Di Mi Do Fr Sa So", "short_months": "Jan Feb Mrz Apr Mai Jun Jul Aug Sep Okt Nov Dez"},
    "ja-JP": {"short_months": "1 2 3 4 5 6 7 8 9 10 11 12"},
    "ru-RU": {"days": "Пн Вт Ср Чт Пт Сб Вс", "short_months": "янв фев мар апр май июн июл авг сен окт ноя дек",
              "months": "Январь Февраль Март Апрель Май Июнь Июль Август Сентябрь Октябрь Ноябрь Декабрь"},
}
# The names of locales that CLDR keeps under another one.
ELSEWHERE = {"ku-Arab-IQ": "ckb", "prs-AF": "fa-AF", "nb-NO": "no", "es-ES_tradnl": "es", "tzm-Latn-DZ": "tzm", "ha-Latn-NG": "ha", "arn-CL": "arn",
             "fil-PH": "fil", "quz-BO": "qu-BO", "quz-EC": "qu-EC", "quz-PE": "qu", "sd-Deva-IN": "sd-Deva", "zh-TW": "zh-Hant", "zh-HK": "zh-Hant-HK",
             "zh-MO": "zh-Hant-MO", "zh-SG": "zh-Hans-SG", "zh-CN": "zh", "tzm-Tfng-MA": "zgh", "tg-Cyrl-TJ": "tg", "sr-Latn-CS": "sr-Latn",
             "sr-Cyrl-CS": "sr", "ca-ES-valencia": "ca", "en-029": "en-001", "iu-Cans-CA": "iu", "chr-Cher-US": "chr", "ff-Latn-SN": "ff",
             "sd-Arab-PK": "sd", "ff-Latn-NG": "ff-Latn-NG", "bs-Latn-BA": "bs", "az-Latn-AZ": "az", "uz-Latn-UZ": "uz", "sr-Cyrl-RS": "sr"}
RIGHT_TO_LEFT = {"Arab", "Hebr", "Syrc", "Thaa", "Nkoo"}
MARKS = re.compile("[\u200e\u200f\u061c]")
DAYS = ("mon", "tue", "wed", "thu", "fri", "sat", "sun")


def pairs(text):
    words = text.split()
    return dict(zip(words[::2], words[1::2]))


class Data:
    """The archive, with what belongs to a locale looked for in it and then in the ones it derives from."""

    def __init__(self, path):
        self.archive = zipfile.ZipFile(path)
        self.files = set(self.archive.namelist())
        self.read = {}

    def json(self, path):
        if path not in self.read:
            self.read[path] = json.loads(self.archive.read(path))
        return self.read[path]

    def supplemental(self, name):
        return self.json(f"cldr-core/supplemental/{name}.json")["supplemental"]

    def folder(self, name):
        """The CLDR locale that holds what a Windows name asks for: itself, or without its last parts."""
        asked = ELSEWHERE.get(name, name)
        parts = asked.split("-")
        forms = ["-".join(parts[:end]) for end in range(len(parts), 0, -1)]
        if len(parts) == 3:
            forms.insert(1, f"{parts[0]}-{parts[2]}")
        return next((form for form in forms if f"cldr-numbers-full/main/{form}/numbers.json" in self.files), None)

    def main(self, package, folder, file):
        return self.json(f"cldr-{package}-full/main/{folder}/{file}.json")["main"][folder]


def picture(pattern, year="yyyy"):
    """A CLDR pattern as a Windows picture: its fields renamed, its text between quotes only where Windows needs them."""
    pattern = MARKS.sub("", pattern).replace("\u202f", " ")
    out = ""
    for part in re.finditer(r"'((?:[^']|'')*)'|(([A-Za-z])\3*)|([^\x00-\x7f\s\u3000]+|[^A-Za-z'])", pattern):
        quoted, run, text = part[1], part[2], part[4]
        if run:
            kind, length = run[0], len(run)
            if kind in "yu":
                out += year
            elif kind in "Ec":
                out += "dddd" if length == 4 else "ddd"
            elif kind == "L":
                out += "M" * length
            elif kind in "ab":
                out += "tt"
            elif kind in "GzBv":
                pass
            else:
                out += run
        elif quoted is not None:
            out += "'" + quoted + "'"
        elif text:
            # A letter outside ASCII needs quotes too: Windows writes them around the words of a date.
            out += f"'{text}'" if any(letter.isalpha() for letter in text) else text
    out = re.sub(r"'(\W*)'", r"\1", out.replace("''", ""))
    return re.sub(r"\s+", lambda found: found[0][0], out).strip()


def text_of(value):
    return value["_value"] if isinstance(value, dict) else value


def clock(times, width):
    """The time in plain spaces where the data has it so; a region may take that form from its language with another way to count hours."""
    own, plain = (picture(text_of(times.get(key, ""))) for key in (width, width + "-alt-ascii"))
    return plain if plain and ("H" in plain) == ("H" in own) else own


def pages_of(name):
    if name in WESTERN:
        return WESTERN[name]
    parts = name.split("-")
    for form in (name, "-".join(parts[:2]), parts[0]):
        for pages, languages in PAGES.items():
            if form in languages.split():
                return pages
    return 850, 1252, 10000, 500


def money_orders(pattern):
    """LOCALE_ICURRENCY and LOCALE_INEGCURR of a currency pattern."""
    positive, _, negative = MARKS.sub("", pattern).replace("\xa0", " ").replace("\u202f", " ").partition(";")
    shape = lambda text: re.sub(r"[#,0.]+", "n", text).replace("¤", "$")
    plain = shape(positive)
    order = {"$n": 0, "n$": 1, "$ n": 2, "n $": 3}.get(plain, 0)
    orders = ["($n)", "-$n", "$-n", "$n-", "(n$)", "-n$", "n-$", "n$-", "-n $", "-$ n", "n $-", "$ n-", "$ -n", "n- $", "($ n)", "(n $)"]
    asked = shape(negative) if negative else "-" + plain
    return order, orders.index(asked) if asked in orders else {0: 1, 1: 5, 2: 9, 3: 8}[order]


def grouping(pattern):
    groups = [len(part) for part in re.sub(r"[^#0,.]", "", pattern.split(";")[0]).split(".")[0].split(",")]
    if len(groups) < 2:
        return "0"
    return f"{groups[-1]};0" if len(groups) == 2 or groups[-1] == groups[-2] else f"{groups[-1]};{groups[-2]};0"


def currency_of(data, region):
    """The money a region uses now, and how many digits it shows."""
    money = data.supplemental("currencyData")["currencyData"]
    code = "USD"
    for entry in money["region"].get(region, []):
        for name, use in entry.items():
            if "_to" not in use and use.get("_tender") != "false":
                code = name
    return code, money["fractions"].get(code, money["fractions"]["DEFAULT"])["_digits"]


def record(data, name):
    folder = data.folder(name)
    if not folder:
        return None
    parts = re.sub("_tradnl|-valencia", "", name).split("-")
    language, region = parts[0], parts[-1]
    script = parts[1] if len(parts) == 3 else None
    code = {"prs": "fa", "quz": "qu", "nb": "nb"}.get(language, language)
    alphabet = data.supplemental("codeMappings")["codeMappings"]
    numbers = data.main("numbers", folder, "numbers")["numbers"]
    path = f"cldr-localenames-full/main/{folder}/localeDisplayNames.json"
    calendars = data.main("localenames", folder, "localeDisplayNames")["localeDisplayNames"].get("types", {}).get("calendar", {}) if path in data.files else {}
    own_calendar = calendars.get("gregorian", "Gregorian Calendar")
    moneys = data.main("numbers", folder, "currencies")["numbers"]["currencies"]
    dates = data.main("dates", folder, "ca-gregorian")["dates"]["calendars"]["gregorian"]
    english = {kind: data.main("localenames", "en", kind)["localeDisplayNames"][kind] for kind in ("languages", "territories", "scripts")}
    own = {}
    for kind in english:
        path = f"cldr-localenames-full/main/{folder}/{kind}.json"
        own[kind] = data.main("localenames", folder, kind)["localeDisplayNames"][kind] if path in data.files else {}
    system = "latn" if "symbols-numberSystem-latn" in numbers else numbers["defaultNumberingSystem"]
    symbols = numbers[f"symbols-numberSystem-{system}"]
    money, digits = currency_of(data, region)
    pattern = numbers[f"currencyFormats-numberSystem-{system}"]["standard"]
    clean = lambda text: MARKS.sub("", text).replace("\uffe5", "\xa5")
    decimal, thousand = clean(symbols["decimal"]), clean(symbols["group"])
    formats, available = dates["dateFormats"], dates["dateTimeFormats"]["availableFormats"]
    times = dates["timeFormats"]
    short = picture(text_of(formats["short"]))
    time, short_time = clock(times, "medium"), clock(times, "short")
    period = dates["dayPeriods"]["format"]["abbreviated"]
    morning, evening = ((clean(period[key]).replace("\u202f", " ").replace("\xa0", " ")) for key in ("am", "pm"))
    # A language that counts to twenty-four has these only when it has words of its own for them.
    if language == "en":
        morning, evening = "AM", "PM"
    elif "H" in time and morning.isascii():
        morning = evening = ""
    order, negative = money_orders(pattern)
    percent = MARKS.sub("", numbers[f"percentFormats-numberSystem-{system}"]["standard"]).replace("\xa0", " ").replace("\u202f", " ")
    percent_order = 1 if re.search(r"0%", percent) else 0 if re.search(r"0 %", percent) else 2 if percent.startswith("%") and " " not in percent else 3
    week = data.supplemental("weekData")["weekData"]
    first = week["firstDay"].get(region, week["firstDay"]["001"])
    whole = week["minDays"].get(region, week["minDays"]["001"])
    papers = data.supplemental("measurementData")["measurementData"]
    likely = data.supplemental("likelySubtags")["likelySubtags"]
    written = script or likely.get(folder, likely.get(code, "x-Latn-x")).split("-")[1]
    native_system = "latn" if language in ("zh", "ja", "ko") else numbers.get("otherNumberingSystems", {}).get("native", "latn")
    shapes = data.supplemental("numberingSystems")["numberingSystems"].get(native_system, {}).get("_digits", "0123456789")
    chinese = {"zh-CN": "Simplified", "zh-SG": "Simplified", "zh-TW": "Traditional", "zh-HK": "Traditional", "zh-MO": "Traditional"}.get(name)
    language_name = {"prs": "Dari", "ku": "Central Kurdish", "quz": "Quechua", "tzm": "Central Atlas Tamazight"}.get(language) or english["languages"].get(code, code)
    country = {"MO": "Macao SAR", "HK": "Hong Kong SAR", "MM": "Myanmar", "BA": "Bosnia and Herzegovina", "TR": "Türkiye", "KR": "Korea", "029": "Caribbean",
               "CS": "Serbia and Montenegro (Former)"}.get(region) or english["territories"].get(region, region)
    native_language = own["languages"].get({"ku": "ckb"}.get(code, code), language_name)
    native_country = own["territories"].get(region, country)
    kind = chinese or (english["scripts"].get(script + "-alt-stand-alone", english["scripts"].get(script)) if script else None)
    # The Simplified and Traditional of Chinese are what tells its locales apart, as the script does for others.
    inside = f"{kind}, {country}" if kind else country
    if name == "ca-ES-valencia":
        inside = f"{country}, Valencian"
    native_kind = own["scripts"].get(script + "-alt-stand-alone", own["scripts"].get(script)) if script else None
    three = next((old for old, new in data.supplemental("aliases")["metadata"]["alias"]["languageAlias"].items()
                  if len(old) == 3 and new["_replacement"] == code and new.get("_reason") == "overlong"), code)
    neutral = {"zh-CN": "zh-Hans", "zh-SG": "zh-Hans", "zh-TW": "zh-Hant", "zh-HK": "zh-Hant", "zh-MO": "zh-Hant"}.get(name) or "-".join(parts[:-1])
    names = lambda group, form, width, keys: [clean(dates[group][form][width][key]) for key in keys]
    months = [str(number) for number in range(1, 13)]
    oem, ansi, mac, ebcdic = pages_of(name)
    fields = {
        "name": name, "language": f"{language_name} ({kind})" if kind else language_name, "country": country, "display": f"{language_name} ({inside})",
        "native_language": f"{native_language} ({native_kind})" if native_kind else native_language, "native_country": native_country,
        "native_display": f"{native_language} ({native_kind + ', ' if native_kind else ''}{native_country})",
        "abbreviated_language": pairs(ABBREVIATIONS).get(name, three.upper()[:3]), "abbreviated_country": alphabet.get(region, {}).get("_alpha3", region),
        "country_code": pairs(DIALLING).get(region, "0"), "iso_language": language, "iso_country": region, "iso_language3": three,
        "iso_country3": alphabet.get(region, {}).get("_alpha3", region), "geo": pairs(GEO).get(region, "244"), "oem_page": str(oem),
        "ansi_page": str(ansi), "mac_page": str(mac), "ebcdic_page": f"{ebcdic:03}", "list": ";" if decimal == "," else ",",
        "measure": "1" if papers["measurementSystem"].get(region) == "US" else "0", "decimal": decimal, "thousand": thousand,
        "grouping": grouping(numbers[f"decimalFormats-numberSystem-{system}"]["standard"]), "native_digits": shapes,
        "digit_substitution": "0" if written == "Arab" else "1", "currency": clean(moneys.get(money, {}).get("symbol", money)), "currency_code": money,
        "money_decimal": clean(symbols.get("currencyDecimal", decimal)), "money_thousand": clean(symbols.get("currencyGroup", thousand)),
        "money_grouping": grouping(pattern), "money_digits": digits, "money_order": str(order), "money_negative": str(negative),
        "date_separator": (re.findall(r"[^dMy' ]+ ?", short) or ["/"])[0], "time_separator": (re.findall(r"[Hh]+([^Hhm' ]+)m", time) or [":"])[0],
        "short_date": short, "long_date": picture(text_of(formats["full"])), "time": time, "short_time": short_time,
        "year_month": picture(available.get("yMMMM", "MMMM y")), "month_day": picture(available.get("MMMMd", "d MMMM")), "am": morning, "pm": evening,
        "currency_name": data.main("numbers", "en", "currencies")["numbers"]["currencies"].get(money, {}).get("displayName", money),
        "native_currency_name": moneys.get(money, {}).get("displayName", money), "calendar": "7" if region == "TH" else "1",
        "paper": "1" if papers["paperSize"].get(region) == "US-Letter" else "9", "first_day": str(DAYS.index(first)),
        "first_week": {"1": "0", "4": "2"}.get(str(whole), "1"), "nan": clean(symbols["nan"]), "infinity": clean(symbols["infinity"]),
        "negative_infinity": "-" + clean(symbols["infinity"]),
        "scripts": {"ja-JP": "Hani;Hira;Jpan;Kana;", "ko-KR": "Hang;Hani;Kore;"}.get(name, {"Hans": "Hani;Hans;", "Hant": "Hani;Hant;"}.get(written, written + ";")),
        "parent": neutral, "console": name if ansi in (437, 1250, 1252, 1253, 1254, 1257, 932, 936, 949, 950) or ansi == 1251 else "en-US",
        "reading": "1" if written in RIGHT_TO_LEFT else "0", "negative_percent": str(percent_order), "positive_percent": str(percent_order),
        "percent": clean(symbols["percentSign"]), "permille": clean(symbols["perMille"]),
        "opentype": f"{pairs(' '.join(OPENTYPE)).get(code, three.upper()):4}" if not chinese else {"Simplified": "ZHS ", "Traditional": "ZHT "}[chinese],
    }
    fields.update(OWN.get(name, {}))
    values = list(fields.values())
    ours = {kind: text.split() for kind, text in OWN_NAMES.get(name, {}).items()}
    values += names("days", "format", "wide", DAYS) + ours.get("days", names("days", "format", "abbreviated", DAYS))
    values += names("days", "format", "short" if "short" in dates["days"]["format"] else "narrow", DAYS)
    alone, inner = names("months", "stand-alone", "wide", months), names("months", "format", "wide", months)
    alone_short, inner_short = names("months", "stand-alone", "abbreviated", months), names("months", "format", "abbreviated", months)
    alone = ours.get("months", alone)
    if "short_months" in ours:
        alone_short = inner_short = ours["short_months"]
    values += alone + alone_short
    values += ["" if same == other else other for same, other in zip(alone, inner)]
    values += ["" if same == other else other for same, other in zip(alone_short, inner_short)]
    era = "A.D." if language == "en" else clean(dates["eras"]["eraAbbr"]["1"])
    values += [era, own_calendar]
    if any("\t" in value or "\n" in value for value in values):
        sys.exit(f"{name}: a tab or an end of line in its data")
    return values


def known_names(folder):
    """The locales the runtime numbers, each number once with the name that is Windows' own."""
    found = {}
    for file, table in (("locale_names.inc", "known_locales"), ("locale_identifiers.inc", "generated_locales")):
        for name, number in re.findall(r'\{u"([\w-]+)", (0x[0-9a-f]+)\}', (folder / file).read_text().partition(table)[2]):
            found.setdefault(int(number, 16), name)
    return found


def quoted(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\t", "\\t") + '"'


def write_records(data, folder):
    kinds = list(FIELDS.values())
    for first, count in list(LISTS.values()) + list(GENITIVE.values()) + [CALENDAR]:
        kinds += range(first, first + count)
    lines = ["// Generated by scripts/generate-locales.py from the Unicode CLDR (Unicode-3.0). Do not edit.\n",
             "// The kind of information of each field, then the locales with their fields between tabs.\n", "constexpr uint16_t record_kinds[]{\n"]
    for start in range(0, len(kinds), 16):
        lines.append("\t" + " ".join(f"{kind:#x}," for kind in kinds[start:start + 16]) + "\n")
    lines += ["};\n", "constexpr LocaleRecord locale_records[]{\n"]
    left, names = [], known_names(folder)
    for identifier, name in sorted(names.items()):
        # A language without a region answers with the data of its first one.
        if identifier & 0xFC00 == 0 or identifier >> 10 >= 0x19:
            continue
        values = record(data, name)
        if not values:
            left.append(name)
            continue
        if len(values) != len(kinds):
            sys.exit(f"{name}: {len(values)} fields in place of {len(kinds)}")
        lines.append(f"\t{{{identifier:#x}, {quoted(chr(9).join(values))}}},\n")
    lines.append("};\n")
    (folder / "locale_records.inc").write_text("".join(lines))
    print(f"{len(lines) - 5 - (len(kinds) + 15) // 16} locales; without data: {' '.join(left)}")


def write_regions(data, folder):
    codes = data.supplemental("codeMappings")["codeMappings"]
    english = data.main("localenames", "en", "territories")["localeDisplayNames"]["territories"]
    moneys = data.main("numbers", "en", "currencies")["numbers"]["currencies"]
    lines = ["""// The regions, as ISO 3166-1 and UN M.49 code them: two-letter and three-letter codes, the three-digit number, the English name, the
// ISO 4217 code and symbol of the currency, and the number Windows gives the region. Generated by scripts/generate-locales.py from the
// Unicode CLDR (Unicode-3.0). Do not edit. Both the runtime and its guest components include it, with GEO_REGION defined to make their
// own entries of the string literals.
"""]
    for region, number in sorted(pairs(GEO).items()):
        code = codes.get(region, {})
        money, _ = currency_of(data, region)
        symbol = MARKS.sub("", moneys.get(money, {}).get("symbol-alt-narrow", money))
        lines.append(f"GEO_REGION({quoted(region)}, {quoted(code.get('_alpha3', region))}, {quoted(code.get('_numeric', '000'))}, "
                     f"{quoted(english[region])}, {quoted(money)}, {quoted(symbol)}, {number})\n")
    (folder / "geo_regions.inc").write_text("".join(lines))


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    data, folder = Data(sys.argv[1]), Path(sys.argv[2])
    write_records(data, folder)
    write_regions(data, folder)


if __name__ == "__main__":
    main()
