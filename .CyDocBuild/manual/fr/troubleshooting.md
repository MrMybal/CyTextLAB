---
id: troubleshooting
title: Dépannage
description: Retrouver le texte d’un PDF, rouvrir un dossier ou vérifier la disponibilité d’un détecteur.
section: Guide utilisateur
parent: overview
order: 2.5
sourceRevision: 1
previous: investigation#case
next: models#install
---

## Le document ne fournit pas de texte exploitable {#empty-text}

Dans un lecteur PDF, essayez de sélectionner et de copier une phrase. Si le document contient seulement des images, utilisez un outil de reconnaissance de texte pour produire un PDF avec une couche texte, ou collez le texte reconnu dans CyTextLab. Vérifiez que la phrase s’affiche dans la visionneuse et que **Synthèse** indique un nombre de mots supérieur à zéro.

## Un document du dossier est manquant ou modifié {#case-file}

Vérifiez le chemin affiché dans le dossier. Rétablissez le fichier d’origine à ce chemin, puis rouvrez le dossier. Le statut **Vérifié** confirme que l’empreinte du fichier correspond à celle enregistrée. [Fonctionnement du dossier](doc:investigation#case).

## Un détecteur est indisponible {#detector}

Ouvrez **Modèles → Gérer les modèles de détection** et vérifiez la révision demandée. Si elle manque, reprenez le téléchargement, puis contrôlez que le modèle apparaît comme installé avant de relancer la détection. [Installer un détecteur](doc:models#install).
