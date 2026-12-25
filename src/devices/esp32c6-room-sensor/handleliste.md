# Handleliste: romsensor på ESP32-C6

Oppdatert 14. november 2026. Alle annonsene er åpnet i nettleser med
levering til Norge, og prisen er lest etter at varianten ble valgt.

- Prisene er i NOK **uten mva**. AliExpress legger på 25 % i kassen.
- Flere priser er kampanjepriser som gjaldt til 18. november. Ordinær pris
  står i parentes.
- **Velg riktig variant.** Mange annonser har en annen vare som standardvalg.
- Vises prisen 10,84 kr, er det en lokkepris for nye kunder.

## Må ha (to noder)

| Antall | Del | Variant å velge | Pris | Merknad |
|---|---|---|---|---|
| 2 | [Seeed XIAO ESP32C6](https://www.aliexpress.com/item/1005008233414789.html) | «XIAO ESP32C6», «1 piece» | 44 (58) per stk | Standardvalget er XIAO RP2040. Deep sleep målt uavhengig til 16,9 µA |
| 3 | [AM312 PIR-modul](https://www.aliexpress.com/item/1005005140420875.html) | «AM312» | 13 per stk | Samme annonse har HC-SR501, SR602 og HC-SR505. Ikke velg dem |
| 2 | [SHT40 temperatur/fukt](https://www.aliexpress.com/item/1005007384462760.html) | «SHT40» | 31 per stk | QWIIC-kontakt. Kan vente: bruk HDC1080 du har først |
| 2 | [OPT3001 lyssensor](https://www.aliexpress.com/item/1005010128834928.html) | «OPT3001 Solder Pin» eller «OPT3001SolderlessPin» | 10 (14) per stk | Annonsen har også OPT3002 og OPT3004. Pass på |
| 1 | [LiitoKala NCR18650B](https://www.aliexpress.com/item/32771532107.html) | «2pcs» | 86 for 2 | Se avsnittet om batteri under |
| 2 | [18650-holder med ledninger](https://www.aliexpress.com/item/4000859859685.html) | «1X18650» | 5 (23) per stk | Ingen annonse oppgir om beskyttede celler (69–70 mm) passer |
| 1 | [Motstander, enkeltverdier](https://www.aliexpress.com/item/1005009874290254.html) | «1M», «3.3M» og «330K», bestilles hver for seg | 30–32 per verdi, 100 stk | 1/4 W metallfilm. 330K er til finn-bryteren-lyset |
| 1 | [100 nF keramiske kondensatorer](https://www.aliexpress.com/item/1005006579533330.html) | «100NF» | 3 for 100 | Støyfilter på lange ledninger og på batterideleren |
| 1 | [Taktile brytere 6×6 mm](https://www.aliexpress.com/item/1005003985634160.html) | «100Pcs» | 39 for 100 | Ti ulike høyder. Passer koblingsbrett |
| 1 | [5 mm lysdioder](https://www.aliexpress.com/item/1005001972958288.html) | «100pcs Green» eller «100pcs White» | 9 for 100 | Ingen lysstyrkedata i annonsen. Test selv ved 10–20 µA |
| 1 | [USB-C-kabel med data](https://www.aliexpress.com/item/1005010798380720.html) | «USB-A to USB-C 10G» + «0.3m» | 26 | Velg A–C eller C–C etter porten på PC-en |

Omtrent 500 kr uten mva for to noder, altså rundt 625 kr med mva.

Det finnes billigere motstander
([denne](https://www.aliexpress.com/item/1005008770047282.html), 3,50 kr per
verdi), men selgeren har bare 11 salg og vurdering 3,7.

### Batteri

LiitoKala-cellen er trolig brukbar, men vær klar over:

- Tittelen sier 3500 mAh. Ekte NCR18650B er 3400 mAh.
- Annonsen sier ikke om cellen har beskyttelseskrets.
- Falske celler forekommer også i «offisielle» butikker.

Celler med sporbart merke (Samsung, LG, Panasonic, Molicel) fra en
forhandler i Norge eller Europa er tryggere. Unngå alt som er merket over
3600 mAh.

Ikke bruk LiFePO4 eller AA-batterier på batteriputene til XIAO. Laderen
lader til 4,2 V, som er farlig for LiFePO4 og for ikke-oppladbare celler.

## Brytere

| Del | Variant å velge | Pris | Merknad |
|---|---|---|---|
| [12×12 mm bryter med hette](https://www.aliexpress.com/item/1005007228327991.html) | «DIP Add White Cap» | 22 for 10 sett | Standardvalget er en SMD-variant. Velg DIP. Større og bedre å treffe enn 6×6 |
| [Belyst taktil bryter, 6 pinner](https://www.aliexpress.com/item/1005004889000258.html) | «White Light» eller «Green Light» + «Button Add Type1 Cap» | 35–37 for 10 | Seks pinner tyder på egne LED-pinner, men det står ikke i annonsen. Mål før bruk. Ville gitt finn-bryteren-lys i samme komponent |
| [TTP223 berøringsmodul](https://www.aliexpress.com/item/1005005321123306.html) | «TTP223» | 14 for 10 | 1,5 µA i lavstrømsmodus. Sjekk at lysdioden på modulen ikke står på |
| [Heltec HTTM](https://www.aliexpress.com/item/10000244359339.html) (har du) | «Blue» + «1 Pcs» | 17,50 ordinær | Hvilestrøm ikke oppgitt noe sted. Kjøpere melder at OUT flyter når den er av, så den trenger en motstand til jord |

## Test det du har før du kjøper

| Del | Vurdering |
|---|---|
| Reed-kontakter (MC-38) | Bruk dem. Null egenforbruk, bare strømmen i motstanden. [Referanseannonse](https://www.aliexpress.com/item/1005013161979237.html), 7 kr per par |
| HDC1080 | Bruk den. 0,1 µA i hvile, ±2 %RH. Trenger minst 2,7 V |
| PIR-moduler | HC-SR501 og HC-SR505 trenger over 4,5 V og er uegnet. AM312 er riktig |
| Heltec HTTM | Mål hvilestrømmen. Over 20–30 µA hører den hjemme på USB |
| CCS811 | Ikke på batteri: krever 20 min kondisjonering etter hver pause |

## Sterkt anbefalt: strømmåling

| Del | Pris | Merknad |
|---|---|---|
| Nordic Power Profiler Kit II (PPK2) | ca. 1000 (mitt anslag, ikke fra AliExpress) | Viser både µA i dvale og toppene ved sending |

Mål alltid via batteriputene ved 3,7–4,0 V. Mates kortet med 3,3 V der,
mangler regulatoren margin og strømmen blir kunstig høy (en bruker målte
ca. 300 µA mot 12 µA).

## Valgfritt

| Del | Variant å velge | Pris | Merknad |
|---|---|---|---|
| [DRV5032 Hall-bryter](https://www.aliexpress.com/item/1005012050712586.html) | «1pcs» | 26 (36) | Dørkontakt uten motstand, 1,6 µA |
| [BME280](https://www.aliexpress.com/item/1005008728942141.html) | «BME280-3.3v» | 37 (59) | Standardvalget er BMP280 uten fukt til 9,72. Sjekk chip-ID: 0x60 er BME280 |
| [HLK-LD2410S mmWave](https://www.aliexpress.com/item/1005006165214992.html) | «HLK-LD2410S Module», «1pcs» | 36 (41) | Ser også stillesittende personer. 0,12 mA, mer enn resten av noden til sammen |
| [LiPo 103450, 2000 mAh](https://www.aliexpress.com/item/1005009606905538.html) | «1 PCS» | 18 (45) | Mindre enn 18650. Beskyttelseskort ikke bekreftet. Sjekk polariteten på pluggen |
| [Koblingsbrett med ledninger](https://www.aliexpress.com/item/1005009212448515.html) | «830 Board Kit 1» | 76 (89) | Hvis du trenger flere |
| [Motstandssett, 30 verdier](https://www.aliexpress.com/item/1005011772534173.html) | «600PCS with box» | 51 (59) | 10 Ω til 1 MΩ. Har ikke 3,3 MΩ |

## Luftkvalitet: egen node på USB

Ingen av gass-sensorene tåler å bli vekket hvert 30. minutt. De har
varmeelement og krever kontinuerlig drift eller lang oppvarming.

| Del | Variant å velge | Pris | Merknad |
|---|---|---|---|
| [SCD41 CO2-sensor](https://www.aliexpress.com/item/1005004251901089.html) | «SCD41 module» | 163 (185) | Standardvalget er SCD40 til 130. SCD41 er den med lavstrømsmodus |
| [SGP40 VOC-sensor](https://www.aliexpress.com/item/1005010495325004.html) | «SGP40» | 59 (70) | 2,6 mA kontinuerlig, må leses hvert sekund |
| [PMS5003 partikkelsensor](https://www.aliexpress.com/item/1005009157717878.html) | ingen varianter | 54 (126) | Med kabel, uten adapterkort. Vifte og laser, trenger 5 V |

Én USB-drevet node per etasje eller rom er det realistiske. CCS811 du har
kan også stå der.

SCD41 kan gå på batteri bak en P-MOSFET
([AO3401](https://www.aliexpress.com/item/1005012517167111.html), velg
«AO3401», 16 kr for 100) med to målinger hvert 30. minutt. Det omtrent
halverer batteritiden, og den må da kalibreres manuelt i frisk luft. Det
finnes ingen ferdig modul for dette; du må lodde SOT-23.

## Ikke kjøp

- HC-SR501 / HC-SR505: trenger over 4,5 V.
- HLK-LD2410B/C: ca. 80 mA, tømmer en 18650 på under to døgn.
- «ESP32-C6 SuperMini»: hundrevis av µA i dvale uten ombygging.
- ENS160, BME680 for gassmåling: for høy strøm eller krever Boschs bibliotek med fast intervall.
- MAX17048 batterimåler: 23 µA mot 2 µA for to motstander.
- Lydsensor: ingen praktisk lavstrømsløsning finnes på AliExpress.

## Strømbudsjett for anbefalt node

| Post | µA |
|---|---|
| XIAO ESP32C6 i deep sleep | 17 |
| AM312 | 15 |
| Reed lukket, 1 MΩ | 3,3 |
| Batterideler 2 × 1 MΩ | 2 |
| SHT40 + OPT3001 | 0,4 |
| Beskyttelseskrets i cellen (anslag) | 1–3 |
| **Sum** | **ca. 40** |

Med rundt 200 oppvåkninger i døgnet gir det ca. 1,8 mAh per døgn, og en
3000 mAh-celle varer da 2,5–3 år. Kostnaden per oppvåkning er et anslag og
må måles.

## Verdt å vite før du kobler

- Bare GPIO 0–7 kan vekke C6 fra deep sleep. På XIAO er det kun D0, D1 og D2
  på pinnerekkene; GPIO 4–7 er loddeputer på undersiden.
- I2C (SHT40, OPT3001, HDC1080) ligger på D4/D5 og kolliderer ikke med
  sensorpinnene.
- Batterideler: bruk 2 × 1 MΩ med 100 nF over den nederste. Seeed foreslår
  2 × 200 kΩ, som trekker ca. 10 µA hele tiden. Med tre sensorer på D0–D2 må
  deleren gå til en pute på undersiden (GPIO 4, 5 eller 6).
- 5V-pinnen er død på batteridrift. PIR-en må mates fra 3V3.
- Med megaohm-motstand og lang ledning til dørkontakten: sett 100 nF over
  inngangen.
- Hold PIR-en unna antennen. Radiosendingen kan gi falske utslag.

## Ikke kjøp ennå (egen PCB, senere)

- ESP32-C6-MINI-1 eller WROOM-1-modul
- Regulator med lav hvilestrøm (f.eks. HT7333 eller MCP1700, sjekk toppstrøm)
- 100–470 µF kondensator nær modulen
- Kretskort fra produsent
