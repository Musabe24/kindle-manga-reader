const languages = {
    arabic: 'Arabisch', chinese: 'Chinesisch', german: 'Deutsch', english: 'Englisch',
    french: 'Franzoesisch', indonesian: 'Indonesisch', italian: 'Italienisch', japanese: 'Japanisch',
    korean: 'Koreanisch', 'multi-lingual': 'Mehrsprachig', polish: 'Polnisch', portuguese: 'Portugiesisch',
    russian: 'Russisch', spanish: 'Spanisch', thai: 'Thailaendisch', turkish: 'Tuerkisch',
    vietnamese: 'Vietnamesisch',
};
const media = {
    manga: 'Manga', webtoon: 'Webtoon', manhwa: 'Manhwa', manhua: 'Manhua',
    comic: 'Comic', novel: 'Novel / Roman', anime: 'Anime',
};
const aliases = { webtoons: 'webtoon', comics: 'comic', animation: 'anime' };
const groups = { language: languages, media };

export function normalizeTags(tags) {
    if (!Array.isArray(tags)) return [];
    return [...new Set(tags.filter(tag => typeof tag === 'string').map(tag => {
        const name = tag.trim().toLowerCase();
        return Object.hasOwn(aliases, name) ? aliases[name] : name;
    }).filter(Boolean))].sort();
}

export function sourceFilterOptions(entries, group) {
    if (!Object.hasOwn(groups, group)) throw new Error('Unbekannte Filtergruppe.');
    const labels = groups[group];
    const used = new Set(entries.flatMap(entry => entry.tags || []));
    return [{ id: 'all', label: 'Alle' }, ...Object.entries(labels)
        .filter(([id]) => used.has(id)).map(([id, label]) => ({ id, label }))
        .sort((a, b) => a.label.localeCompare(b.label, 'de'))];
}

export function matchSources(entries, query, language, kind, displayLabel) {
    if ((language && !Object.hasOwn(languages, language)) || (kind && !Object.hasOwn(media, kind)))
        throw new Error('Unbekannter Quellenfilter.');
    const needle = query.trim().toLowerCase();
    return entries.filter(entry => {
        const tags = entry.tags || [];
        return (!language || tags.includes(language)) && (!kind || tags.includes(kind)) &&
            (!needle || [entry.id, entry.label, displayLabel(entry.label)]
                .some(value => value.toLowerCase().includes(needle)));
    });
}
