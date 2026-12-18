# Source des données : PMData

Données brutes : PMData (Thambawita et al., "PMData: A Sports Logging Dataset", ACM MMSys 2020)
Page du jeu de données : https://datasets.simula.no/pmdata
Dépôt OSF : https://osf.io/vx4bk
Licence : CC BY 4.0

Téléchargement : depuis le dépôt OSF, fichier par fichier, pour p02 à p05 (6 fichiers par participant).
L'archive complète (1,4 Go) n'a pas été téléchargée.

Participants utilisés : p02, p03, p05 (entraînement), p04 (test)

Fichiers utilisés par participant : heart_rate.json, exercise.json, steps.json
Fichiers non utilisés (résumés journaliers) : resting_heart_rate.json, sedentary_minutes.json, very_active_minutes.json

Reconstruire le jeu de données :
1. Placer les dossiers p02 à p05 dans un dossier "pmdata", à côté du script
2. python make_dataset_final.py --pmdata pmdata --out dataset_final --train p02 p03 p05 --test p04