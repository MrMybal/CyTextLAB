---
id: analysis
title: Vues d’analyse
description: Lire les fréquences, la structure, les caractères cachés, le style, les comparaisons et les résultats des outils.
section: Guide utilisateur
parent: overview
order: 1
sourceRevision: 2
---

## Explorer le texte {#explore}

- **Fréquences** compte les mots et les suites de deux à quatre mots, avec leur taux pour 1 000. Masquez les mots grammaticaux pour garder le vocabulaire porteur de sens, et sélectionnez une ligne pour surligner chaque occurrence.
- **Concordance** liste chaque occurrence d’un mot ou d’une expression avec les mots qui l’entourent, ainsi que les cooccurrents.
- **Structure** affiche les blocs, les phrases et les segments thématiques. Triez les phrases par longueur pour repérer les cas atypiques.

## Chercher ce que l’œil ne voit pas {#hidden}

**Caractères cachés** comporte cinq onglets :

- **Caractères** : caractères de contrôle, bidirectionnels, invisibles, espaces inhabituelles, écritures mélangées et caractères trompeurs, avec leur point de code et leur nom.
- **Messages cachés** : texte décodé depuis des caractères d’étiquette Unicode (ASCII dissimulé), des motifs binaires de largeur nulle, des sélecteurs de variante ou des espaces de fin de ligne.
- **Encodage** : marques d’ordre des octets, fins de ligne mélangées, octets perdus, mojibake, accents codés de deux façons et fichiers lus en Windows-1252.
- **Typographie** : apostrophes, guillemets, points de suspension, tirets et espaces avant la ponctuation. Plusieurs conventions dans un même texte peuvent révéler des sources assemblées.
- **Données encodées** : suites en base64, hexadécimal, encodage pour cent, binaire ou décimal qui se décodent en données lisibles.

## Style et comparaison {#style}

- **Stylométrie** trace la distance de style le long du document. Les pics peuvent signaler un second auteur ou un passage collé.
- **Comparaison** place un document B à côté du texte analysé : différences par ligne ou par mot, passages communs, distance de style et mots caractéristiques.
- **Cryptanalyse** affiche les fréquences des lettres et l’indice de coïncidence, classe les décalages de César, estime la longueur d’une clé de Vigenère et retrouve la clé.

## Outils et détecteurs {#tools}

**Outils et plugins** calcule les indices de lisibilité du français. Un score Kandel–Moles plus élevé indique une lecture plus facile ; pour Gunning–Conquet et LIX, un score plus élevé indique une difficulté plus grande. **Signaux IA** lance les détecteurs facultatifs une fois leurs modèles installés. Un score est une indication statistique, jamais une preuve.
