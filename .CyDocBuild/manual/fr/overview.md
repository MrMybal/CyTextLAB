---
id: overview
title: Manuel de CyTextLab
description: Lancer l’application et examiner un document.
section: Guide utilisateur
order: 0
sourceRevision: 2
---

CyTextLab est un atelier local d’examen de textes : caractères cachés, traces de conversion, ruptures de style, passages communs, attribution d’auteur et chiffrements classiques. Chaque observation renvoie à sa position exacte dans le document. L’application Windows propose l’anglais et le français dans **Affichage → Langue**.

## Examiner un document {#getting-started}

1. Lancez `bin/CyTextLab.exe` depuis le paquet installé.
2. Ouvrez un fichier avec **Ctrl+O**, déposez-le sur la fenêtre ou collez un texte avec **Ctrl+Maj+V**. CyTextLab lit les fichiers texte, Markdown, PDF, Word (DOCX), OpenDocument (ODT), e-mail (EML) et HTML.
3. L’analyse démarre aussitôt. **Synthèse** affiche les chiffres clés, les alertes et la provenance du fichier : SHA-256, encodage, auteur, dates ou relais de messagerie quand le fichier les contient.
4. Choisissez une vue dans la colonne de gauche. Sélectionnez une ligne pour la surligner dans la **visionneuse** à droite. Cliquez sur un caractère pour inspecter son point de code et ses octets, et appuyez sur **Ctrl+F** pour rechercher.

## Conserver et partager votre travail {#saving}

- **Ctrl+S** enregistre le rapport JSON, avec toutes les valeurs et leurs positions en octets.
- **Ctrl+P** exporte le rapport d’expertise en page HTML, imprimable en PDF.
- Le dossier conserve les documents d’une enquête et vos annotations. Voir [enquêtes](doc:investigation).

Poursuivez avec [les vues d’analyse](doc:analysis), [les enquêtes](doc:investigation), [l’installation des modèles](doc:models) ou [les clients MCP](doc:mcp).
