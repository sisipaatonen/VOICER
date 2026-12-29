# VOICER

VOICER on Audio Unit -liitännäinen macOS:lle. Se muuttaa raidallasi olevan laulun tai puheen
toiseksi ääneksi. VOICER äänittää oton, muuntaa sen taustalla ja soittaa tuloksen samassa
kohdassa aikajanaa. Kaikki tapahtuu omalla Macillasi ilman nettiyhteyttä.

![VOICER-liitännäinen](docs/voicer.png)

## Asennus

Tarvitset Macin, jossa on macOS 12 tai uudempi, 2 Gt vapaata levytilaa ja
Audio Unit -liitännäisiä tukevan musiikkiohjelman, kuten Logic Pron tai GarageBandin.

1. Lataa asennusohjelma [julkaisusivulta](https://github.com/sisipaatonen/VOICER/releases).
   Valitse **Apple-Silicon**, jos Macissasi on M1-siru tai uudempi, ja **Intel**, jos Mac on
   vanhempi. Näet sirun Omenavalikon kohdasta *Tietoja tästä Macista*.
2. Avaa asennusohjelma. macOS voi ilmoittaa, ettei se pysty vahvistamaan kehittäjää. Avaa
   silloin *Järjestelmäasetukset → Tietosuoja ja suojaus*, vieritä alas ja salli asennus.
   Englanninkielisessä macOS:ssä painikkeen nimi on **Open Anyway**.
3. Käynnistä musiikkiohjelma uudelleen ja lisää **Voicer RVC** lauluraidalle.

## Käyttö

VOICER on tehty kahteen työhön:

- **Laulun korjaaminen.** Laula väärä sana tai huono kohta itse, ja VOICER muuntaa sen
  artistin ääneksi.
- **Demon tekeminen.** Laula koko kappale itse ja kuuntele, miltä se kuulostaa sen artistin
  äänellä, jolle tarjoat kappaletta.

Molempiin tarvitset artistin äänimallin ja artistin luvan.

1. Lisää VOICER raidalle, jolle laulat, ja valitse ääni **Voice**-painikkeesta. Raidalla on
   aina yksi ääni. Lisää duettoa ja taustalauluja varten oma VOICER jokaiselle raidalle.
2. Paina **Record**, käynnistä toisto hieman ennen kohtaa ja laula. Pysäytä toisto, kun kohta
   on valmis. VOICER leikkaa hiljaisuuden alusta ja lopusta.
3. Odota muunnosta. Ensimmäinen muunnos asennuksen jälkeen kestää pisimpään.
4. Soita kohta uudelleen, niin kuulet uuden äänen.

Näyttö kulkee toiston mukana. Kirkkaat kohdat on muunnettu, ja himmeät kohdat soivat
alkuperäisinä. Alareunan kapea palkki näyttää koko raidan ja kaikki sen otot.

- **Laula kohta uudelleen**, jos otto ei onnistunut. Uusi otto korvaa vanhan.
- **Poista otto** napsauttamalla sitä ja painamalla **Remove**.
- **Undo** kumoaa viimeisen muutoksen.
- **Vaihda ääni**, niin VOICER muuntaa kaikki raidan otot uudella äänellä.

### Lisää ääni

Paina **Voice**. **Make a voice** avaa Model Makerin, joka opettaa uuden äänen kansiollisesta
äänitteitä. Paras tulos syntyy, kun kansiossa on vähintään kymmenen minuuttia yhden ihmisen
puhtaita äänitteitä. **Add a voice file** tuo valmiin RVC-äänen eli `.pth`-tiedoston.

Äänimalli jäljittelee tiettyä ihmistä. Käytä vain äänitteitä, joihin sinulla on oikeus, ja
kysy lupa ennen kuin teet tai jaat mallin toisen ihmisen äänestä.

## Mihin VOICERia saa käyttää

**STIG-ääntä** saa käyttää esimerkiksi demoihin ja meemeihin. Sitä ei saa käyttää
musiikissa, jonka julkaiset ja myyt.

**VOICER-ohjelmaa** saa käyttää myös kaupalliseen työhön, kun valitset jonkin muun äänen,
johon sinulla on oikeudet. Äänimoottori on [Applio](https://github.com/IAHispano/Applio),
jolla on MIT-lisenssi. Tiedosto [THIRD_PARTY.md](THIRD_PARTY.md) luettelee kaikki VOICERin
sisältämät ohjelmistot ja niiden lisenssit.

## Ilmoita ongelmasta

Paina liitännäisessä tai Model Makerissa **Copy log** ja liitä teksti
[uuteen ilmoitukseen](https://github.com/sisipaatonen/VOICER/issues/new). Loki kertoo Macisi
mallin, musiikkiohjelman, asetukset ja viimeisen muunnoksen tiedot. Siinä ei ole ääntä.

## Kehittäjille

Tarvitset näitä ohjeita vain, jos haluat muuttaa VOICERia. Asenna Xcode Command Line Tools,
CMake ja [uv](https://docs.astral.sh/uv/).

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j8
```

```bash
engine/build_engine.sh
```

```bash
installer/build_pkg.sh --engine build/engine --build build --voices voices --out dist
```

| Kansio | Sisältö |
| --- | --- |
| `src`, `include` | Liitännäinen |
| `tools` | Model Maker |
| `engine` | Mukana tulevan Python-moottorin rakennus ja skriptit, joita liitännäinen ajaa |
| `installer` | Asennusohjelman rakennus |
| `tests` | Pieni testiohjelma, joka äänittää, muuntaa ja soittaa liitännäisen läpi |

GitHub Actions rakentaa molemmat asennusohjelmat jokaisen muutoksen jälkeen. Sitten se
asentaa ne puhtaille Maceille, tarkistaa liitännäisen ja muuntaa sillä oikeaa puhetta.

### Uuden version julkaisu

1. Liitä mukaan tulevat äänet (`.pth`-tiedostot) julkaisuun, jonka tunniste on `voices`.
2. Muuta tiedostoa `VERSION` ja vie muutos `main`-haaraan. Kun kaikki testit menevät läpi,
   Actions tekee julkaisuluonnoksen, jossa on molemmat asennusohjelmat. Luonnoksen näkevät
   vain ne, joilla on kirjoitusoikeus.
3. Kokeile asennusohjelmaa, lue luonnos ja julkaise se. GitHub lisää versiotunnisteen.

Asennusohjelman voi allekirjoittaa, kun lisäät arkistoon nämä salaisuudet:
`APPLE_CERTIFICATES_P12` (base64-muodossa, sisältää Developer ID Application- ja
Installer-varmenteet), `APPLE_CERTIFICATES_PASSWORD`, `DEVELOPER_ID_APPLICATION`,
`DEVELOPER_ID_INSTALLER`, `NOTARY_KEY_P8`, `NOTARY_KEY_ID` ja `NOTARY_ISSUER`.
