---
id: overview
title: Manuel de CyTextLab
description: Lancer l’application et examiner un document.
section: Guide utilisateur
order: 0
sourceRevision: 4
previous:
next: analysis#explore
---

CyTextLab est un atelier local d’examen de textes : caractères cachés, traces de conversion, ruptures de style, passages communs, attribution d’auteur et chiffrements classiques. Chaque observation renvoie à sa position exacte dans le document. L’application propose l’anglais et le français dans **Affichage → Langue**.

## Examiner un document {#getting-started}

Avant de commencer, préparez un court texte ou un document dont le texte est sélectionnable.

```steps
{"items": [{"title": "Ouvrir un premier texte", "body": "Lancez `bin/CyTextLab.exe` sous Windows. Sous Ubuntu, utilisez `cytextlab` après l’installation du paquet Debian, ou `bin/CyTextLab` depuis l’archive extraite. Ouvrez un fichier avec **Ctrl+O**, déposez-le sur la fenêtre ou collez du texte avec **Ctrl+Maj+V**. Formats pris en charge : texte, Markdown, PDF, Word (DOCX), OpenDocument (ODT), e-mail (EML) et HTML.", "result": "L’analyse démarre et **Synthèse** affiche les chiffres clés et les alertes. Les métadonnées disponibles, comme l’encodage ou les relais de messagerie, dépendent du fichier.", "troubleshooting": "Si aucun texte exploitable ne s’affiche, consultez le [dépannage](doc:troubleshooting#empty-text)."}, {"title": "Retrouver une occurrence", "body": "Ouvrez **Fréquences** et sélectionnez une ligne. Dans la visionneuse, cliquez sur un caractère pour lire son point de code et ses octets. **Ctrl+F** permet de rechercher un autre passage.", "result": "Les occurrences de la ligne sélectionnée sont surlignées dans la visionneuse."}]}
```

## Conserver et partager votre travail {#saving}

- **Ctrl+S** enregistre le rapport JSON, avec toutes les valeurs et leurs positions en octets.
- **Ctrl+P** exporte le rapport d’expertise en page HTML, imprimable en PDF.
- Le dossier conserve les documents d’une enquête et vos annotations. Voir [enquêtes](doc:investigation).

Poursuivez avec [les vues d’analyse](doc:analysis), [les enquêtes](doc:investigation), [l’installation des modèles](doc:models) ou [les clients MCP](doc:mcp).

```diagram
{"type": "flow", "title": "Du document au rapport", "description": "Le rapport rassemble les résultats examinés et les annotations du dossier.", "nodes": [{"id": "open", "label": "Importer le texte", "x": 0, "y": 0}, {"id": "review", "label": "Examiner les indices", "x": 240, "y": 0}, {"id": "report", "label": "Exporter le rapport", "x": 480, "y": 0}], "edges": [{"to": "review", "from": "open"}, {"to": "report", "from": "review"}]}
```
