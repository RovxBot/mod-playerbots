DELETE FROM ai_playerbot_texts WHERE name = 'maintenance_protected_error';
DELETE FROM ai_playerbot_texts_chance WHERE name = 'maintenance_protected_error';

INSERT INTO ai_playerbot_texts
    (id, name, text, say_type, reply_type, text_loc1, text_loc2, text_loc3, text_loc4, text_loc5, text_loc6, text_loc7, text_loc8)
VALUES
    (1963, 'maintenance_protected_error', 'Maintenance is blocked by the character protection policy.', 0, 0,
     '캐릭터 보호 정책으로 인해 정비가 차단되었습니다.',
     'La maintenance est bloquée par la politique de protection des personnages.',
     'Die Wartung wird durch die Charakterschutzrichtlinie blockiert.',
     '角色保护策略阻止了维护。',
     '角色保護政策阻止了維護。',
     'La política de protección de personajes impide el mantenimiento.',
     'La política de protección de personajes impide el mantenimiento.',
     'Обслуживание заблокировано политикой защиты персонажей.');

INSERT INTO ai_playerbot_texts_chance (name, probability) VALUES ('maintenance_protected_error', 100);
