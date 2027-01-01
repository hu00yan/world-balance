create table t(id int primary key, v text);
insert into t select g, 'value-' || g from generate_series(1,200) g;
create index t_v on t(v);
update t set v = 'upd-' || id where id % 3 = 0;
select count(*), sum(id) from t;
checkpoint;
