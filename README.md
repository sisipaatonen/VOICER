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

1. Valitse ääni painikkeilla **Previous** ja **Next** tai napsauta äänen nimeä.
2. Paina **Record**, soita kohta musiikkiohjelmassa ja pysäytä toisto.
3. Odota muunnosta. Ensimmäinen muunnos asennuksen jälkeen kestää pisimpään.
4. Soita sama kohta uudelleen, niin kuulet uuden äänen.

**Redo** muuntaa viimeisen oton uudelleen, kun olet vaihtanut ääntä. **Clear** poistaa
muunnetut otot, ja raita soi taas alkuperäisenä.

### Lisää ääni

**Add voice** tuo minkä tahansa RVC-äänen eli `.pth`-tiedoston. **Make voice** avaa Model
Makerin, joka opettaa uuden äänen kansiollisesta äänitteitä. Paras tulos syntyy, kun
kansiossa on vähintään kymmenen minuuttia yhden ihmisen puhtaita äänitteitä.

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
