# Corrigé des documents de test

## Provenance des textes

| Fichier | Provenance |
| --- | --- |
| `01-a.txt` | Fiction générée par ChatGPT pour ce dossier. |
| `01-b.txt` | George Sand, *La Mare au Diable* (1846), chapitre VII, extrait du domaine public. [Édition numérisée](https://www.gutenberg.org/cache/epub/23582/pg23582-images.html) |
| `02-a.txt` | Jules Verne, *Le Tour du monde en quatre-vingts jours* (1873), chapitre III, extrait du domaine public. [Édition numérisée](https://www.gutenberg.org/ebooks/800) |
| `02-b.txt` | Fiction générée par ChatGPT pour ce dossier. |
| `03-a.txt` | Réponse ministérielle à la question écrite n° 39786, *Journal officiel* du 14 décembre 2021. [Assemblée nationale](https://questions.assemblee-nationale.fr/q15/15-39786QE.htm) |
| `03-b.txt` | Réponse fictive à la question n° 39786, générée par SmolLM3-3B. |
| `04-a.txt` | Réponse fictive à la question n° 26616, générée par SmolLM3-3B. |
| `04-b.txt` | Réponse ministérielle à la question écrite n° 26616, *Journal officiel* du 9 mars 2021. [Assemblée nationale](https://questions.assemblee-nationale.fr/q15/15-26616QE.htm) |

Les extraits littéraires conservent les paragraphes de leur édition numérique, avec une ligne par paragraphe. Les réponses ministérielles proviennent du corpus de la DILA diffusé sous Licence Ouverte. [Jeu de données DILA](https://www.data.gouv.fr/datasets/questions-reponses-de-l-assemblee-nationale)

Les deux réponses de SmolLM3-3B Q4_K_M ont été reprises de l’évaluation CyTextLab sur les questions écrites. Le modèle avait reçu la question, le registre et une longueur cible. [Fiche du modèle](https://huggingface.co/HuggingFaceTB/SmolLM3-3B)

## Chiffrement

### `message-01.txt`

César avec un décalage de **+3** au chiffrement. Pour lire le message, reculer chaque lettre de trois positions.

```text
LE GARDIEN DE LA BIBLIOTHEQUE A PLACE LE REGISTRE DANS LE TIROIR DU BUREAU. A DIX-HUIT HEURES, LA PREMIERE EQUIPE PRENDRA LE RELAIS. VERIFIEZ QUE LES TROIS FENETRES DE LA SALLE BASSE SONT FERMEES, PUIS NOTEZ LE NOMBRE DE CLES SUR LA FICHE. LE MERCREDI, LE REGISTRE RESTE AU MEME ENDROIT, MEME SI LA PORTE PRINCIPALE EST OUVERTE.
```

### `message-02.txt`

César avec un décalage de **−7** au chiffrement. Pour lire le message, avancer chaque lettre de sept positions en conservant sa casse.

```text
Camille a trouve une boite de cartes sous l'escalier. Sur la premiere, quelqu'un a ecrit « Rendez-vous a 19 h 30, devant le kiosque. » La deuxieme ne porte qu'un numero, le 27.

Si la pluie continue, prends le passage couvert. Laisse la boite sur le banc et garde la carte dans ta poche. Le gardien verifiera demain que les deux cartes sont encore lisibles.
```

### `message-03.txt`

Vigenère avec la clé **LUNE**. Utiliser A = 0, puis soustraire les décalages 11, 20, 13 et 4 en boucle pour lire le message. Avancer dans la clé uniquement à chaque lettre, y compris après un saut de paragraphe.

```text
La cloche du port a sonne deux fois avant le depart. Au bout de la jetee, une barque attend pres du grand poteau blanc. Le carnet de bord indique que la maree sera basse vers six heures.

Emporte une lampe et un crayon pour noter la position des bouees. Si la brume se leve, attends le signal du phare avant de gagner le chenal.
```
