---
id: analysis
title: Analyses et rapports
description: Lire les fréquences, la structure, les observations Unicode et les indices de lisibilité.
section: Guide utilisateur
parent: overview
order: 1
sourceRevision: 1
---

## Explorer les résultats {#results}

- **Fréquences** affiche les effectifs et les taux pour 1 000 mots.
- **Structure** affiche les blocs et leurs intervalles en octets dans le texte extrait en UTF-8. Les titres Markdown, les listes, les citations et les blocs de code sont identifiés par leur type.
- **Unicode** affiche les observations sur les caractères, leurs points de code et leur position en octets.
- **Outils** exécute un outil enregistré. Dans le paquet Windows qui inclut le plugin de lisibilité française, choisissez Kandel–Moles, Gunning–Conquet ou LIX. Un score Kandel–Moles plus élevé indique une lecture estimée plus facile. Pour Gunning–Conquet et LIX, un score plus élevé indique une difficulté estimée plus grande.

## Enregistrer un rapport {#report}

Le rapport JSON contient l’empreinte SHA-256 de la source, les paramètres d’analyse, les versions du moteur et les résultats. Importez un fichier pour identifier ses octets d’origine dans le rapport. Une modification du texte crée une nouvelle source pour l’analyse suivante. Conservez le fichier d’origine pour pouvoir reproduire l’analyse.
