--! args: -u NOSUCHUSER -p x -b
select current_user from rdb$database;
